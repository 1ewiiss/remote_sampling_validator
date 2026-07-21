#ifndef SRC_CORE_SIMPLE_RANDOM_SAMPLING_H_
#define SRC_CORE_SIMPLE_RANDOM_SAMPLING_H_

#include <cstdint>

#include "sampling_engine.h"

namespace sampling {

struct SimpleRandomSamplingParameters {
    int sample_count = 0;
    std::uint64_t random_seed = 0;
    int maximum_attempts = 0;
};

class SimpleRandomSampling : public SamplingEngine {
public:
    SimpleRandomSampling(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const SimpleRandomSamplingParameters& parameters);

    OperationResult Generate(QVector<Sample>* samples) const override;

private:
    SimpleRandomSamplingParameters parameters_;
};

}  // namespace sampling

#endif  // SRC_CORE_SIMPLE_RANDOM_SAMPLING_H_
