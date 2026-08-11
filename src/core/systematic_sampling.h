#ifndef SRC_CORE_SYSTEMATIC_SAMPLING_H_
#define SRC_CORE_SYSTEMATIC_SAMPLING_H_

#include <cstdint>

#include "sampling_engine.h"

namespace sampling {

/** @brief Grid spacing, origin offset, and reproducibility settings. */
struct SystematicSamplingParameters {
    /** Positive horizontal spacing in the shared raster/ROI CRS units. */
    double spacing_x = 0.0;
    /** Positive vertical spacing in the shared raster/ROI CRS units. */
    double spacing_y = 0.0;
    /** Fixed horizontal offset in [0, spacing_x), ignored for random start. */
    double offset_x = 0.0;
    /** Fixed vertical offset in [0, spacing_y), ignored for random start. */
    double offset_y = 0.0;
    /** Selects reproducible random offsets within one grid cell. */
    bool random_start = false;
    /** Seed used only when random_start is true. */
    std::uint64_t random_seed = 0;
};

class SystematicSampling : public SamplingEngine {
public:
    /**
     * @brief Configures a fixed-spacing grid in map-coordinate units.
     * @param raster_reader Non-owning open classification raster.
     * @param roi_reader Non-owning open study area in the raster CRS.
     * @param parameters Positive spacing, offsets, seed and random-start mode.
     * @param cancellation Optional probe observed while traversing the grid.
     * @thread_safety All dependencies must outlive the engine and remain confined
     *                with it to one worker thread.
     */
    SystematicSampling(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const SystematicSamplingParameters& parameters,
        const std::function<bool()>& cancellation = {});

    /**
     * @brief Generates every valid grid point within both ROI and raster.
     * @param samples Receives the complete ordered grid sample set only on success;
     *        prior contents remain unchanged on failure or cancellation.
     * @return Success when at least one valid point exists and the grid does not
     *         exceed ten million candidate positions.
     * @thread_safety Runs synchronously on the thread owning the bound readers.
     */
    OperationResult Generate(QVector<Sample>* samples) const override;

private:
    static constexpr long long kMaximumGridPointCount = 10000000;
    SystematicSamplingParameters parameters_;
};

}  // namespace sampling

#endif  // SRC_CORE_SYSTEMATIC_SAMPLING_H_
