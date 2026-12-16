#include "cluster_sampling.h"

#include <algorithm>
#include <limits>
#include <random>

#include "cluster_layer.h"
#include "vector_reader.h"

namespace sampling {

ClusterSampling::ClusterSampling(
    const RasterReader* raster_reader,
    const VectorReader* roi_reader,
    const ClusterLayer* cluster_layer,
    const ClusterSamplingParameters& parameters,
    const std::function<bool()>& cancellation)
    : SamplingEngine(raster_reader, roi_reader, cancellation),
      cluster_layer_(cluster_layer),
      parameters_(parameters) {}

OperationResult ClusterSampling::Generate(QVector<Sample>* samples) const {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }
    const OperationResult reader_result = ValidateReaders();
    if (!reader_result.ok) {
        return reader_result;
    }
    if (cluster_layer_ == nullptr || !cluster_layer_->IsOpen()) {
        return OperationResult::Fail("Cluster layer is not open");
    }
    if (parameters_.cluster_count <= 0 || parameters_.samples_per_cluster <= 0) {
        return OperationResult::Fail(
            "Cluster count and samples per cluster must be positive");
    }
    if (parameters_.cluster_count
        > std::numeric_limits<int>::max() / parameters_.samples_per_cluster) {
        return OperationResult::Fail("Requested cluster sample count is too large");
    }

    QStringList available_ids;
    for (const QString& cluster_id : cluster_layer_->ClusterIds()) {
        if (IsCancellationRequested()) {
            return OperationResult::Fail("Sampling cancelled");
        }
        if (cluster_layer_->Intersects(cluster_id, roi_reader_)) {
            available_ids.push_back(cluster_id);
        }
    }
    if (parameters_.cluster_count > available_ids.size()) {
        return OperationResult::Fail(
            QString("Requested %1 clusters but only %2 are available in the study area")
                .arg(parameters_.cluster_count)
                .arg(available_ids.size()));
    }

    std::mt19937_64 random_engine(parameters_.random_seed);
    std::shuffle(available_ids.begin(), available_ids.end(), random_engine);

    const int automatic_attempts =
        parameters_.samples_per_cluster > std::numeric_limits<int>::max() / 1000
            ? std::numeric_limits<int>::max()
            : std::max(10000, parameters_.samples_per_cluster * 1000);
    const int maximum_attempts = parameters_.maximum_attempts_per_cluster > 0
                                     ? parameters_.maximum_attempts_per_cluster
                                     : automatic_attempts;
    if (maximum_attempts < parameters_.samples_per_cluster) {
        return OperationResult::Fail(
            "Maximum cluster attempts is smaller than samples per cluster");
    }

    QVector<Sample> generated_samples;
    generated_samples.reserve(
        parameters_.cluster_count * parameters_.samples_per_cluster);
    int selected_cluster_count = 0;
    for (const QString& cluster_id : available_ids) {
        if (IsCancellationRequested()) {
            return OperationResult::Fail("Sampling cancelled");
        }
        if (selected_cluster_count == parameters_.cluster_count) {
            break;
        }
        ClusterExtent extent;
        OperationResult result = cluster_layer_->GetExtent(cluster_id, &extent);
        if (!result.ok) {
            return result;
        }
        const VectorExtent& roi_extent = roi_reader_->info().extent;
        extent.min_x = std::max(extent.min_x, roi_extent.min_x);
        extent.min_y = std::max(extent.min_y, roi_extent.min_y);
        extent.max_x = std::min(extent.max_x, roi_extent.max_x);
        extent.max_y = std::min(extent.max_y, roi_extent.max_y);
        if (extent.min_x >= extent.max_x || extent.min_y >= extent.max_y) {
            continue;
        }
        std::uniform_real_distribution<double> x_distribution(
            extent.min_x, extent.max_x);
        std::uniform_real_distribution<double> y_distribution(
            extent.min_y, extent.max_y);
        int cluster_sample_count = 0;
        QVector<Sample> cluster_samples;
        cluster_samples.reserve(parameters_.samples_per_cluster);
        for (int attempt = 0;
             attempt < maximum_attempts
             && cluster_sample_count < parameters_.samples_per_cluster;
             ++attempt) {
            if ((attempt & 255) == 0 && IsCancellationRequested()) {
                return OperationResult::Fail("Sampling cancelled");
            }
            const double x = x_distribution(random_engine);
            const double y = y_distribution(random_engine);
            if (!cluster_layer_->Contains(cluster_id, x, y)
                || !roi_reader_->Contains(x, y)) {
                continue;
            }
            std::optional<Sample> sample;
            result = BuildSample(
                x, y, generated_samples.size() + cluster_samples.size() + 1,
                SamplingMethod::kCluster, &sample);
            if (!result.ok) {
                return result;
            }
            if (!sample) {
                continue;
            }
            sample->cluster_id = cluster_id;
            cluster_samples.push_back(std::move(*sample));
            ++cluster_sample_count;
        }
        if (cluster_sample_count == parameters_.samples_per_cluster) {
            generated_samples += cluster_samples;
            ++selected_cluster_count;
        }
    }
    if (selected_cluster_count != parameters_.cluster_count) {
        return OperationResult::Fail(
            QString("Requested %1 clusters but only %2 were available for sampling")
                .arg(parameters_.cluster_count)
                .arg(selected_cluster_count));
    }
    *samples = std::move(generated_samples);
    return OperationResult::Ok("Cluster samples generated successfully");
}

}  // namespace sampling
