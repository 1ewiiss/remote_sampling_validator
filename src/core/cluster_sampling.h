#ifndef SRC_CORE_CLUSTER_SAMPLING_H_
#define SRC_CORE_CLUSTER_SAMPLING_H_

#include <cstdint>

#include "sampling_engine.h"

namespace sampling {

class ClusterLayer;

/** @brief Two-stage cluster selection and within-cluster sampling settings. */
struct ClusterSamplingParameters {
    /** Number of complete clusters to choose; must be positive. */
    int cluster_count = 0;
    /** Number of valid raster samples required in each cluster. */
    int samples_per_cluster = 0;
    /** Seed controlling cluster order and within-cluster coordinates. */
    std::uint64_t random_seed = 0;
    /** Per-cluster attempt cap, or zero to derive it from the sample count. */
    int maximum_attempts_per_cluster = 0;
};

class ClusterSampling : public SamplingEngine {
public:
    /**
     * @brief Configures two-stage sampling over caller-owned cluster geometry.
     * @param raster_reader Non-owning open classification raster.
     * @param roi_reader Non-owning open study area in the raster CRS.
     * @param cluster_layer Non-owning open clusters in the shared raster/ROI CRS;
     *        OGR geometry ownership remains with the layer.
     * @param parameters Cluster count, per-cluster count, seed and retry bound.
     * @param cancellation Optional cooperative cancellation probe.
     * @thread_safety All dependencies must outlive the engine and remain confined
     *                with it to one worker thread.
     */
    ClusterSampling(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const ClusterLayer* cluster_layer,
        const ClusterSamplingParameters& parameters,
        const std::function<bool()>& cancellation = {});

    /**
     * @brief Selects intersecting clusters and samples within each selected polygon.
     * @param samples Receives cluster_count * samples_per_cluster samples only on
     *        success; prior contents remain unchanged on failure or cancellation.
     * @return Success only when the requested number of complete clusters is sampled.
     * @thread_safety Runs synchronously on the thread owning readers and OGR geometry.
     */
    OperationResult Generate(QVector<Sample>* samples) const override;

private:
    const ClusterLayer* cluster_layer_ = nullptr;
    ClusterSamplingParameters parameters_;
};

}  // namespace sampling

#endif  // SRC_CORE_CLUSTER_SAMPLING_H_
