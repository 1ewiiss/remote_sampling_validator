#ifndef SRC_CORE_SIMPLE_RANDOM_SAMPLING_H_
#define SRC_CORE_SIMPLE_RANDOM_SAMPLING_H_

#include <cstdint>

#include "sampling_engine.h"

namespace sampling {

/** @brief Inputs controlling deterministic rejection sampling inside the ROI. */
struct SimpleRandomSamplingParameters {
    /** Required number of samples; must be positive. */
    int sample_count = 0;
    /** Seed for reproducible coordinates and ordering. */
    std::uint64_t random_seed = 0;
    /** Attempt cap, or zero to derive a bounded cap from sample_count. */
    int maximum_attempts = 0;
};

class SimpleRandomSampling : public SamplingEngine {
public:
    /**
     * @brief Configures reproducible random sampling within an open ROI.
     * @param raster_reader Non-owning open classification raster.
     * @param roi_reader Non-owning open study area in the raster CRS.
     * @param parameters Count, seed and bounded retry settings.
     * @param cancellation Optional cooperative cancellation probe.
     * @thread_safety All dependencies must outlive the engine and remain confined
     *                with it to one worker thread.
     */
    SimpleRandomSampling(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const SimpleRandomSamplingParameters& parameters,
        const std::function<bool()>& cancellation = {});

    /**
     * @brief Generates the requested random samples within the ROI extent.
     * @param samples Receives the complete set only on success; prior contents
     *        remain unchanged on validation, exhaustion, or cancellation failure.
     * @return Success after exactly sample_count valid raster pixels are sampled.
     * @thread_safety Runs synchronously on the thread owning the bound readers.
     */
    OperationResult Generate(QVector<Sample>* samples) const override;

private:
    SimpleRandomSamplingParameters parameters_;
};

}  // namespace sampling

#endif  // SRC_CORE_SIMPLE_RANDOM_SAMPLING_H_
