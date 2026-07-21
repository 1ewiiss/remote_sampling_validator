#ifndef SRC_CORE_STRATIFIED_SAMPLING_H_
#define SRC_CORE_STRATIFIED_SAMPLING_H_

#include <cstdint>

#include "sampling_engine.h"

namespace sampling {

class StrataLayer;

enum class StratificationMode {
    kRasterClass,
    kExternalLayer,
};

enum class StratumAllocation {
    kProportional,
    kEqual,
};

struct StratifiedSamplingParameters {
    int sample_count = 0;
    StratificationMode mode = StratificationMode::kRasterClass;
    StratumAllocation allocation = StratumAllocation::kProportional;
    std::uint64_t random_seed = 0;
};

class StratifiedSampling : public SamplingEngine {
public:
    StratifiedSampling(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const StrataLayer* strata_layer,
        const StratifiedSamplingParameters& parameters);

    OperationResult Generate(QVector<Sample>* samples) const override;
    OperationResult BuildPlan(QVector<StratumPlanRow>* plan) const;

private:
    const StrataLayer* strata_layer_ = nullptr;
    StratifiedSamplingParameters parameters_;
};

}  // namespace sampling

#endif  // SRC_CORE_STRATIFIED_SAMPLING_H_
