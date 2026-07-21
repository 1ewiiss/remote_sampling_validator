#ifndef SRC_CORE_SYSTEMATIC_SAMPLING_H_
#define SRC_CORE_SYSTEMATIC_SAMPLING_H_

#include <cstdint>

#include "sampling_engine.h"

namespace sampling {

struct SystematicSamplingParameters {
    double spacing_x = 0.0;
    double spacing_y = 0.0;
    double offset_x = 0.0;
    double offset_y = 0.0;
    bool random_start = false;
    std::uint64_t random_seed = 0;
};

class SystematicSampling : public SamplingEngine {
public:
    SystematicSampling(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const SystematicSamplingParameters& parameters);

    OperationResult Generate(QVector<Sample>* samples) const override;

private:
    static constexpr long long kMaximumGridPointCount = 10000000;
    SystematicSamplingParameters parameters_;
};

}  // namespace sampling

#endif  // SRC_CORE_SYSTEMATIC_SAMPLING_H_
