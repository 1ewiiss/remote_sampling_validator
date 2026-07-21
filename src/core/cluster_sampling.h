#ifndef SRC_CORE_CLUSTER_SAMPLING_H_
#define SRC_CORE_CLUSTER_SAMPLING_H_

#include <cstdint>

#include "sampling_engine.h"

namespace sampling {

class ClusterLayer;

struct ClusterSamplingParameters {
    int cluster_count = 0;
    int samples_per_cluster = 0;
    std::uint64_t random_seed = 0;
    int maximum_attempts_per_cluster = 0;
};

class ClusterSampling : public SamplingEngine {
public:
    ClusterSampling(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const ClusterLayer* cluster_layer,
        const ClusterSamplingParameters& parameters);

    OperationResult Generate(QVector<Sample>* samples) const override;

private:
    const ClusterLayer* cluster_layer_ = nullptr;
    ClusterSamplingParameters parameters_;
};

}  // namespace sampling

#endif  // SRC_CORE_CLUSTER_SAMPLING_H_
