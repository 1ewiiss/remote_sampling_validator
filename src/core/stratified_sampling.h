#ifndef SRC_CORE_STRATIFIED_SAMPLING_H_
#define SRC_CORE_STRATIFIED_SAMPLING_H_

#include <cstdint>
#include <map>

#include "sampling_engine.h"

namespace sampling {

class StrataLayer;

/** @brief Source of stratum identifiers for valid raster pixels. */
enum class StratificationMode {
    kRasterClass,
    kExternalLayer,
};

/** @brief Rule for allocating the requested count among nonempty strata. */
enum class StratumAllocation {
    kProportional,
    kEqual,
};

/** @brief Count, source, allocation, and seed for stratified reservoir sampling. */
struct StratifiedSamplingParameters {
    /** Required total across all strata; must be positive. */
    int sample_count = 0;
    /** Raster-class or external-polygon source of stratum IDs. */
    StratificationMode mode = StratificationMode::kRasterClass;
    /** Proportional or capacity-aware equal allocation. */
    StratumAllocation allocation = StratumAllocation::kProportional;
    /** Seed controlling reservoir replacement within each stratum. */
    std::uint64_t random_seed = 0;
};

class StratifiedSampling : public SamplingEngine {
public:
    /**
     * @brief Configures raster-class or external-vector stratified sampling.
     * @param raster_reader Non-owning open classification raster.
     * @param roi_reader Non-owning open study area in the raster CRS.
     * @param strata_layer Non-owning open layer required for external strata mode;
     *        its OGR geometry remains owned by the layer.
     * @param parameters Total count, allocation rule and deterministic seed.
     * @param cancellation Optional cooperative cancellation probe.
     * @thread_safety All dependencies must outlive the engine and remain confined
     *                with it to one worker thread.
     */
    StratifiedSampling(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const StrataLayer* strata_layer,
        const StratifiedSamplingParameters& parameters,
        const std::function<bool()>& cancellation = {});

    /**
     * @brief Generates the complete sample set from the calculated allocation.
     * @param samples Receives exactly sample_count samples only on success; prior
     *        contents remain unchanged on validation, cancellation, or data failure.
     * @return Success after reservoir sampling every allocation, otherwise failure.
     * @thread_safety Runs synchronously on the dependency-owning worker thread.
     */
    OperationResult Generate(QVector<Sample>* samples) const override;
    /**
     * @brief Generates samples using an already approved stratum allocation plan.
     * @param samples Receives exactly sample_count samples only on success.
     * @param expected_plan Plan produced by BuildPlan(); its per-stratum target
     *        counts are reused without rescanning the whole raster.
     * @return Success after reservoir sampling every planned allocation.
     * @thread_safety Runs synchronously on the dependency-owning worker thread.
     */
    OperationResult GenerateWithPlan(
        QVector<Sample>* samples,
        const QVector<StratumPlanRow>* expected_plan) const;
    /**
     * @brief Computes per-stratum candidate counts and deterministic allocations.
     * @param plan Receives the complete plan only on success; prior contents remain
     *        unchanged on validation, cancellation, or scan failure.
     * @return Success when every requested sample can be allocated.
     * @thread_safety Scans GDAL-backed readers row by row on their owning thread.
     */
    OperationResult BuildPlan(QVector<StratumPlanRow>* plan) const;

private:
    OperationResult ValidateConfiguration() const;
    OperationResult GenerateWithAllocations(
        const std::map<QString, int>& allocations,
        QVector<Sample>* samples) const;

    const StrataLayer* strata_layer_ = nullptr;
    StratifiedSamplingParameters parameters_;
};

}  // namespace sampling

#endif  // SRC_CORE_STRATIFIED_SAMPLING_H_
