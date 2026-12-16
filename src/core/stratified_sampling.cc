#include "stratified_sampling.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <utility>
#include <vector>

#include "raster_reader.h"
#include "strata_layer.h"
#include "vector_reader.h"

namespace sampling {
namespace {

using CandidateCounts = std::map<QString, long long>;
using Allocations = std::map<QString, int>;

struct Candidate {
    double x = 0.0;
    double y = 0.0;
    int classified_label = -1;
    QString stratum_id;
};

struct Reservoir {
    long long seen_count = 0;
    int target_count = 0;
    std::vector<Candidate> candidates;
};

QString ResolveStratumId(
    StratificationMode mode,
    int classified_label,
    const StrataLayer* strata_layer,
    double x,
    double y) {
    if (mode == StratificationMode::kRasterClass) {
        return QString::number(classified_label);
    }
    return strata_layer->FindStratumId(x, y);
}

OperationResult CountCandidates(
    const RasterReader& raster_reader,
    const VectorReader& roi_reader,
    const StrataLayer* strata_layer,
    StratificationMode mode,
    CandidateCounts* counts,
    long long* total_count,
    const std::function<bool()>& cancellation) {
    if (counts == nullptr || total_count == nullptr) {
        return OperationResult::Fail("Candidate count output is null");
    }

    PixelMask roi_mask;
    OperationResult mask_result = roi_reader.BuildPixelMask(
        raster_reader.info(), &roi_mask);
    if (!mask_result.ok) {
        return mask_result;
    }

    const RasterInfo& info = raster_reader.info();
    const int column_min = roi_mask.column_offset;
    const int row_min = roi_mask.row_offset;
    const int row_max = roi_mask.row_offset + roi_mask.height - 1;
    const double origin_x = info.geo_transform[0];
    const double origin_y = info.geo_transform[3];
    const double pixel_width = info.geo_transform[1];
    const double row_shear_x = info.geo_transform[2];
    const double column_shear_y = info.geo_transform[4];
    const double pixel_height = info.geo_transform[5];

    CandidateCounts next_counts;
    long long next_total_count = 0;
    std::vector<int> row_labels;
    std::vector<std::uint8_t> row_no_data;
    for (int row = row_min; row <= row_max; ++row) {
        if (cancellation && cancellation()) {
            return OperationResult::Fail("Sampling cancelled");
        }
        const auto* included = roi_mask.data.data()
            + static_cast<std::size_t>(row - row_min) * roi_mask.width;
        OperationResult result = raster_reader.ReadRowWindow(
            column_min, row, roi_mask.width, included, &row_labels, &row_no_data);
        if (!result.ok) {
            return result;
        }
        double y = origin_y
                   + (static_cast<double>(column_min) + 0.5) * column_shear_y
                   + (static_cast<double>(row) + 0.5) * pixel_height;
        double x = origin_x
                   + (static_cast<double>(column_min) + 0.5) * pixel_width
                   + (static_cast<double>(row) + 0.5) * row_shear_x;
        for (int index = 0; index < roi_mask.width;
             ++index, x += pixel_width, y += column_shear_y) {
            if (row_no_data[index] != 0) {
                continue;
            }
            const int classified_label = row_labels[index];
            const QString stratum_id = ResolveStratumId(
                mode, classified_label, strata_layer, x, y);
            if (stratum_id.isEmpty()) {
                continue;
            }
            ++next_counts[stratum_id];
            ++next_total_count;
        }
    }
    *counts = std::move(next_counts);
    *total_count = next_total_count;
    return OperationResult::Ok();
}

Allocations ProportionalAllocations(
    const CandidateCounts& counts,
    long long total_count,
    int sample_count) {
    struct Remainder {
        QString stratum_id;
        long double value = 0.0;
    };

    Allocations allocations;
    std::vector<Remainder> remainders;
    int allocated_count = 0;
    for (const auto& item : counts) {
        const long double exact = static_cast<long double>(sample_count)
                                  * static_cast<long double>(item.second)
                                  / static_cast<long double>(total_count);
        const int base = static_cast<int>(std::floor(exact));
        allocations[item.first] = base;
        allocated_count += base;
        remainders.push_back({item.first, exact - static_cast<long double>(base)});
    }
    std::sort(remainders.begin(), remainders.end(), [](const Remainder& left, const Remainder& right) {
        if (left.value != right.value) {
            return left.value > right.value;
        }
        return left.stratum_id < right.stratum_id;
    });
    for (int index = 0; allocated_count < sample_count; ++index) {
        ++allocations[remainders[static_cast<std::size_t>(index)].stratum_id];
        ++allocated_count;
    }
    return allocations;
}

Allocations EqualAllocations(const CandidateCounts& counts, int sample_count) {
    Allocations allocations;
    for (const auto& item : counts) {
        allocations[item.first] = 0;
    }

    int remaining = sample_count;
    while (remaining > 0) {
        std::vector<QString> active_strata;
        for (const auto& item : counts) {
            if (allocations[item.first] < item.second) {
                active_strata.push_back(item.first);
            }
        }
        if (active_strata.empty()) {
            break;
        }

        const int share = remaining / static_cast<int>(active_strata.size());
        if (share == 0) {
            for (const QString& stratum_id : active_strata) {
                if (remaining == 0) {
                    break;
                }
                ++allocations[stratum_id];
                --remaining;
            }
            continue;
        }

        for (const QString& stratum_id : active_strata) {
            const long long capacity = counts.at(stratum_id) - allocations[stratum_id];
            const int addition = static_cast<int>(std::min<long long>(capacity, share));
            allocations[stratum_id] += addition;
            remaining -= addition;
        }
    }
    return allocations;
}

}  // namespace

StratifiedSampling::StratifiedSampling(
    const RasterReader* raster_reader,
    const VectorReader* roi_reader,
    const StrataLayer* strata_layer,
    const StratifiedSamplingParameters& parameters,
    const std::function<bool()>& cancellation)
    : SamplingEngine(raster_reader, roi_reader, cancellation),
      strata_layer_(strata_layer),
      parameters_(parameters) {}

OperationResult StratifiedSampling::BuildPlan(
    QVector<StratumPlanRow>* plan) const {
    if (plan == nullptr) {
        return OperationResult::Fail("Stratum plan output is null");
    }
    const OperationResult reader_result = ValidateReaders();
    if (!reader_result.ok) {
        return reader_result;
    }
    if (parameters_.sample_count <= 0) {
        return OperationResult::Fail("Stratified sample count must be positive");
    }
    if (parameters_.mode != StratificationMode::kRasterClass
        && parameters_.mode != StratificationMode::kExternalLayer) {
        return OperationResult::Fail("Stratification mode is invalid");
    }
    if (parameters_.allocation != StratumAllocation::kProportional
        && parameters_.allocation != StratumAllocation::kEqual) {
        return OperationResult::Fail("Stratum allocation is invalid");
    }
    if (parameters_.mode == StratificationMode::kExternalLayer
        && (strata_layer_ == nullptr || !strata_layer_->IsOpen())) {
        return OperationResult::Fail("External strata layer is not open");
    }

    CandidateCounts counts;
    long long total_count = 0;
    OperationResult result = CountCandidates(
        *raster_reader_, *roi_reader_, strata_layer_, parameters_.mode,
        &counts, &total_count, cancellation_);
    if (!result.ok) {
        return result;
    }
    if (counts.empty()) {
        return OperationResult::Fail("No valid stratified sampling candidates were found");
    }
    if (total_count < parameters_.sample_count) {
        return OperationResult::Fail(
            "Requested sample count exceeds valid stratified candidates");
    }

    const Allocations allocations = parameters_.allocation == StratumAllocation::kProportional
                                        ? ProportionalAllocations(
                                              counts, total_count, parameters_.sample_count)
                                        : EqualAllocations(counts, parameters_.sample_count);
    QVector<StratumPlanRow> next_plan;
    next_plan.reserve(static_cast<int>(allocations.size()));
    for (const auto& allocation : allocations) {
        StratumPlanRow row;
        row.stratum_id = allocation.first;
        row.statistic = QString::number(counts.at(allocation.first));
        row.planned_sample_count = allocation.second;
        next_plan.push_back(std::move(row));
    }
    *plan = std::move(next_plan);
    return OperationResult::Ok("Stratum plan built successfully");
}

OperationResult StratifiedSampling::Generate(QVector<Sample>* samples) const {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }
    OperationResult result = ValidateConfiguration();
    if (!result.ok) {
        return result;
    }

    CandidateCounts counts;
    long long total_count = 0;
    result = CountCandidates(
        *raster_reader_, *roi_reader_, strata_layer_, parameters_.mode,
        &counts, &total_count, cancellation_);
    if (!result.ok) {
        return result;
    }
    if (counts.empty()) {
        return OperationResult::Fail("No valid stratified sampling candidates were found");
    }
    if (total_count < parameters_.sample_count) {
        return OperationResult::Fail("Requested sample count exceeds valid stratified candidates");
    }

    const Allocations allocations = parameters_.allocation == StratumAllocation::kProportional
                                        ? ProportionalAllocations(
                                              counts, total_count, parameters_.sample_count)
                                        : EqualAllocations(counts, parameters_.sample_count);
    return GenerateWithAllocations(allocations, samples);
}

OperationResult StratifiedSampling::GenerateWithPlan(
    QVector<Sample>* samples,
    const QVector<StratumPlanRow>* expected_plan) const {
    if (samples == nullptr || expected_plan == nullptr) {
        return OperationResult::Fail("Stratified plan output is null");
    }
    OperationResult result = ValidateConfiguration();
    if (!result.ok) {
        return result;
    }

    std::map<QString, int> allocations;
    int planned_total = 0;
    for (const StratumPlanRow& row : *expected_plan) {
        if (row.stratum_id.isEmpty() || row.planned_sample_count < 0) {
            return OperationResult::Fail("Stratified plan contains an invalid row");
        }
        allocations[row.stratum_id] = row.planned_sample_count;
        planned_total += row.planned_sample_count;
    }
    if (planned_total != parameters_.sample_count) {
        return OperationResult::Fail(
            "Stratified plan total does not match the requested sample count");
    }
    return GenerateWithAllocations(allocations, samples);
}

OperationResult StratifiedSampling::ValidateConfiguration() const {
    const OperationResult reader_result = ValidateReaders();
    if (!reader_result.ok) {
        return reader_result;
    }
    if (parameters_.sample_count <= 0) {
        return OperationResult::Fail("Stratified sample count must be positive");
    }
    if (parameters_.mode != StratificationMode::kRasterClass
        && parameters_.mode != StratificationMode::kExternalLayer) {
        return OperationResult::Fail("Stratification mode is invalid");
    }
    if (parameters_.allocation != StratumAllocation::kProportional
        && parameters_.allocation != StratumAllocation::kEqual) {
        return OperationResult::Fail("Stratum allocation is invalid");
    }
    if (parameters_.mode == StratificationMode::kExternalLayer
        && (strata_layer_ == nullptr || !strata_layer_->IsOpen())) {
        return OperationResult::Fail("External strata layer is not open");
    }
    return OperationResult::Ok();
}

OperationResult StratifiedSampling::GenerateWithAllocations(
    const std::map<QString, int>& allocations,
    QVector<Sample>* samples) const {
    std::map<QString, Reservoir> reservoirs;
    for (const auto& allocation : allocations) {
        Reservoir reservoir;
        reservoir.target_count = allocation.second;
        reservoir.candidates.reserve(static_cast<std::size_t>(allocation.second));
        reservoirs.emplace(allocation.first, std::move(reservoir));
    }

    std::mt19937_64 random_engine(parameters_.random_seed);

    PixelMask roi_mask;
    OperationResult result = roi_reader_->BuildPixelMask(
        raster_reader_->info(), &roi_mask);
    if (!result.ok) {
        return result;
    }

    const RasterInfo& info = raster_reader_->info();
    const int column_min = roi_mask.column_offset;
    const int row_min = roi_mask.row_offset;
    const int row_max = roi_mask.row_offset + roi_mask.height - 1;
    const double origin_x = info.geo_transform[0];
    const double origin_y = info.geo_transform[3];
    const double pixel_width = info.geo_transform[1];
    const double row_shear_x = info.geo_transform[2];
    const double column_shear_y = info.geo_transform[4];
    const double pixel_height = info.geo_transform[5];

    std::vector<int> row_labels;
    std::vector<std::uint8_t> row_no_data;
    for (int row = row_min; row <= row_max; ++row) {
        if (IsCancellationRequested()) {
            return OperationResult::Fail("Sampling cancelled");
        }
        const auto* included = roi_mask.data.data()
            + static_cast<std::size_t>(row - row_min) * roi_mask.width;
        result = raster_reader_->ReadRowWindow(
            column_min, row, roi_mask.width, included, &row_labels, &row_no_data);
        if (!result.ok) {
            return result;
        }
        double y = origin_y
                   + (static_cast<double>(column_min) + 0.5) * column_shear_y
                   + (static_cast<double>(row) + 0.5) * pixel_height;
        double x = origin_x
                   + (static_cast<double>(column_min) + 0.5) * pixel_width
                   + (static_cast<double>(row) + 0.5) * row_shear_x;
        for (int index = 0; index < roi_mask.width;
             ++index, x += pixel_width, y += column_shear_y) {
            if (row_no_data[index] != 0) {
                continue;
            }
            const int classified_label = row_labels[index];
            const QString stratum_id = ResolveStratumId(
                parameters_.mode, classified_label, strata_layer_, x, y);
            const auto reservoir_iterator = reservoirs.find(stratum_id);
            if (stratum_id.isEmpty() || reservoir_iterator == reservoirs.end()) {
                continue;
            }

            Reservoir& reservoir = reservoir_iterator->second;
            ++reservoir.seen_count;
            if (reservoir.target_count == 0) {
                continue;
            }
            Candidate candidate{x, y, classified_label, stratum_id};
            if (reservoir.candidates.size()
                < static_cast<std::size_t>(reservoir.target_count)) {
                reservoir.candidates.push_back(std::move(candidate));
                continue;
            }
            std::uniform_int_distribution<long long> distribution(0, reservoir.seen_count - 1);
            const long long replacement_index = distribution(random_engine);
            if (replacement_index < reservoir.target_count) {
                reservoir.candidates[static_cast<std::size_t>(replacement_index)]
                    = std::move(candidate);
            }
        }
    }

    QVector<Sample> generated_samples;
    generated_samples.reserve(parameters_.sample_count);
    for (const auto& item : reservoirs) {
        if (IsCancellationRequested()) {
            return OperationResult::Fail("Sampling cancelled");
        }
        const Reservoir& reservoir = item.second;
        if (reservoir.candidates.size() != static_cast<std::size_t>(reservoir.target_count)) {
            return OperationResult::Fail("A stratum has fewer candidates than its allocation");
        }
        for (const Candidate& candidate : reservoir.candidates) {
            std::optional<Sample> sample;
            result = BuildSample(
                candidate.x,
                candidate.y,
                generated_samples.size() + 1,
                SamplingMethod::kStratified,
                &sample);
            if (!result.ok) {
                return result;
            }
            if (!sample) {
                return OperationResult::Fail("A selected stratum pixel is no longer valid");
            }
            sample->stratum_id = candidate.stratum_id;
            generated_samples.push_back(std::move(*sample));
        }
    }
    if (generated_samples.size() != parameters_.sample_count) {
        return OperationResult::Fail("Stratified allocation did not produce the requested sample count");
    }

    *samples = std::move(generated_samples);
    return OperationResult::Ok("Stratified samples generated successfully");
}

}  // namespace sampling
