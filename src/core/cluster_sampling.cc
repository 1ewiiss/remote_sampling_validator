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
    const ClusterSamplingParameters& parameters)
    : SamplingEngine(raster_reader, roi_reader),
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
    if (parameters_.cluster_count > cluster_layer_->ClusterCount()) {
        return OperationResult::Fail(
            "Requested cluster count exceeds available clusters");
    }
    if (parameters_.cluster_count
        > std::numeric_limits<int>::max() / parameters_.samples_per_cluster) {
        return OperationResult::Fail("Requested cluster sample count is too large");
    }

    QStringList selected_ids = cluster_layer_->ClusterIds();
    std::mt19937_64 random_engine(parameters_.random_seed);
    std::shuffle(selected_ids.begin(), selected_ids.end(), random_engine);
    selected_ids = selected_ids.mid(0, parameters_.cluster_count);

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
    for (const QString& cluster_id : selected_ids) {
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
            return OperationResult::Fail(
                "Selected cluster does not intersect the study area");
        }
        std::uniform_real_distribution<double> x_distribution(
            extent.min_x, extent.max_x);
        std::uniform_real_distribution<double> y_distribution(
            extent.min_y, extent.max_y);
        int cluster_sample_count = 0;
        for (int attempt = 0;
             attempt < maximum_attempts
             && cluster_sample_count < parameters_.samples_per_cluster;
             ++attempt) {
            const double x = x_distribution(random_engine);
            const double y = y_distribution(random_engine);
            if (!cluster_layer_->Contains(cluster_id, x, y)
                || !roi_reader_->Contains(x, y)) {
                continue;
            }
            Sample sample;
            result = BuildSample(
                x, y, generated_samples.size() + 1,
                SamplingMethod::kCluster, &sample);
            if (!result.ok) {
                continue;
            }
            sample.cluster_id = cluster_id;
            generated_samples.push_back(std::move(sample));
            ++cluster_sample_count;
        }
        if (cluster_sample_count != parameters_.samples_per_cluster) {
            return OperationResult::Fail(
                QString("Could generate only %1 of %2 samples in cluster %3")
                    .arg(cluster_sample_count)
                    .arg(parameters_.samples_per_cluster)
                    .arg(cluster_id));
        }
    }
    *samples = std::move(generated_samples);
    return OperationResult::Ok("Cluster samples generated successfully");
}

}  // namespace sampling
