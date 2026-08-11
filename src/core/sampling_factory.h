#ifndef SRC_CORE_SAMPLING_FACTORY_H_
#define SRC_CORE_SAMPLING_FACTORY_H_

#include <functional>

#include "core_types.h"

namespace sampling {

class RasterReader;
class VectorReader;

class SamplingFactory {
public:
    /**
     * @brief Counts unique clusters intersecting the current study area.
     * @param file_path Vector cluster dataset.
     * @param id_field Attribute containing stable cluster identifiers.
     * @param target_projection_wkt ROI CRS accepted as EPSG or WKT; an empty
     *        value preserves source coordinates.
     * @param roi_reader Non-owning open study area that outlives the call and is
     *        expressed in the target CRS.
     * @param available_cluster_count Receives the distinct intersecting-cluster
     *        count only on success; must be non-null.
     * @return Success after the vector layer is read, transformed, and intersected;
     *         otherwise a diagnostic with the output unchanged.
     * @thread_safety Runs GDAL/OGR work synchronously on the calling thread; the
     *                ROI reader must not be used concurrently.
     */
    static OperationResult CountAvailableClusters(
        const QString& file_path,
        const QString& id_field,
        const QString& target_projection_wkt,
        const VectorReader* roi_reader,
        int* available_cluster_count);

    /**
     * @brief Builds a deterministic allocation plan for raster or vector strata.
     * @param raster_reader Non-owning open classification raster.
     * @param roi_reader Non-owning open study area in the raster CRS.
     * @param parameters Stratified settings; external layer paths and fields are
     *        used only for external-layer stratification.
     * @param plan Receives the complete ordered plan only on success; its prior
     *        contents remain unchanged on failure.
     * @return Success when all candidate pixels can be counted and allocated.
     * @thread_safety Runs synchronously on the thread owning both readers and any
     *                temporary GDAL/OGR layer state.
     */
    static OperationResult BuildStratumPlan(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const SamplingParameters& parameters,
        QVector<StratumPlanRow>* plan);

    /**
     * @brief Generates samples using the selected algorithm without cancellation.
     * @param method One of the four concrete sampling methods; kUnknown fails.
     * @param raster_reader Non-owning open classification raster.
     * @param roi_reader Non-owning open study area in the raster CRS.
     * @param parameters Method-specific settings; spacing uses shared CRS units.
     * @param samples Receives the complete generated set only on success.
     * @param expected_plan Optional stratified preview contract; when supplied for
     *        stratified sampling, generation fails if current strata no longer match.
     * @return Success after complete generation, otherwise a validation or sampling
     *         failure with @p samples unchanged.
     * @thread_safety Executes synchronously on the reader-owning thread; readers
     *                and their GDAL/OGR state must not be accessed concurrently.
     */
    static OperationResult Generate(
        SamplingMethod method,
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const SamplingParameters& parameters,
        QVector<Sample>* samples,
        const QVector<StratumPlanRow>* expected_plan = nullptr);

    /**
     * @brief Generates samples while cooperatively observing cancellation.
     * @param method One of the four concrete sampling methods; kUnknown fails.
     * @param raster_reader Non-owning open classification raster.
     * @param roi_reader Non-owning open study area in the raster CRS.
     * @param parameters Method-specific settings; spacing uses shared CRS units.
     * @param samples Receives the complete generated set only on success.
     * @param expected_plan Optional stratified preview contract checked before
     *        stratified output is published.
     * @param cancellation Optional callback returning true to cancel without
     *        replacing @p samples.
     * @return Success after complete generation, or a validation, cancellation,
     *         or sampling failure with @p samples unchanged.
     * @thread_safety Readers, temporary OGR layers, and the callback are used
     *                synchronously on the calling worker thread.
     */
    static OperationResult Generate(
        SamplingMethod method,
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const SamplingParameters& parameters,
        QVector<Sample>* samples,
        const QVector<StratumPlanRow>* expected_plan,
        const std::function<bool()>& cancellation);
};

}  // namespace sampling

#endif  // SRC_CORE_SAMPLING_FACTORY_H_
