#include "systematic_sampling.h"

#include <cmath>
#include <random>

#include "vector_reader.h"

namespace sampling {
namespace {

double GridCoordinateCount(double start, double maximum, double spacing) {
    if (start > maximum) {
        return 0.0;
    }
    return std::floor((maximum - start) / spacing) + 1.0;
}

}  // namespace

SystematicSampling::SystematicSampling(
    const RasterReader* raster_reader,
    const VectorReader* roi_reader,
    const SystematicSamplingParameters& parameters,
    const std::function<bool()>& cancellation)
    : SamplingEngine(raster_reader, roi_reader, cancellation),
      parameters_(parameters) {}

OperationResult SystematicSampling::Generate(QVector<Sample>* samples) const {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }
    const OperationResult reader_result = ValidateReaders();
    if (!reader_result.ok) {
        return reader_result;
    }
    if (!std::isfinite(parameters_.spacing_x) || !std::isfinite(parameters_.spacing_y)
        || parameters_.spacing_x <= 0.0 || parameters_.spacing_y <= 0.0) {
        return OperationResult::Fail("Systematic spacing must be finite and positive");
    }

    double offset_x = parameters_.offset_x;
    double offset_y = parameters_.offset_y;
    if (parameters_.random_start) {
        std::mt19937_64 random_engine(parameters_.random_seed);
        std::uniform_real_distribution<double> x_distribution(0.0, parameters_.spacing_x);
        std::uniform_real_distribution<double> y_distribution(0.0, parameters_.spacing_y);
        offset_x = x_distribution(random_engine);
        offset_y = y_distribution(random_engine);
    } else if (!std::isfinite(offset_x) || !std::isfinite(offset_y)
               || offset_x < 0.0 || offset_x >= parameters_.spacing_x
               || offset_y < 0.0 || offset_y >= parameters_.spacing_y) {
        return OperationResult::Fail("Systematic offsets must be within their spacing intervals");
    }

    const VectorExtent& extent = roi_reader_->info().extent;
    const double start_x = extent.min_x + offset_x;
    const double start_y = extent.min_y + offset_y;
    const double columns = GridCoordinateCount(start_x, extent.max_x, parameters_.spacing_x);
    const double rows = GridCoordinateCount(start_y, extent.max_y, parameters_.spacing_y);
    if (columns <= 0 || rows <= 0) {
        return OperationResult::Fail("Systematic grid contains no positions");
    }
    if (!std::isfinite(columns) || !std::isfinite(rows) || columns * rows > kMaximumGridPointCount) {
        return OperationResult::Fail("Systematic grid exceeds the ten-million-position limit");
    }

    const auto column_count = static_cast<long long>(columns);
    const auto row_count = static_cast<long long>(rows);
    QVector<Sample> generated_samples;
    for (long long row = 0; row < row_count; ++row) {
        if (IsCancellationRequested()) {
            return OperationResult::Fail("Sampling cancelled");
        }
        const double y = start_y + static_cast<double>(row) * parameters_.spacing_y;
        for (long long column = 0; column < column_count; ++column) {
            if ((column & 255) == 0 && IsCancellationRequested()) {
                return OperationResult::Fail("Sampling cancelled");
            }
            const double x = start_x + static_cast<double>(column) * parameters_.spacing_x;
            if (!roi_reader_->Contains(x, y)) {
                continue;
            }
            std::optional<Sample> sample;
            const OperationResult sample_result = BuildSample(
                x,
                y,
                generated_samples.size() + 1,
                SamplingMethod::kSystematic,
                &sample);
            if (!sample_result.ok) {
                return sample_result;
            }
            if (sample) {
                generated_samples.push_back(std::move(*sample));
            }
        }
    }
    if (generated_samples.isEmpty()) {
        return OperationResult::Fail("Systematic grid has no valid points inside both ROI and raster");
    }

    *samples = std::move(generated_samples);
    return OperationResult::Ok("Systematic samples generated successfully");
}

}  // namespace sampling
