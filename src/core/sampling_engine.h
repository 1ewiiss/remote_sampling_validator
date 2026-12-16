#ifndef SRC_CORE_SAMPLING_ENGINE_H_
#define SRC_CORE_SAMPLING_ENGINE_H_

#include <functional>
#include <optional>

#include <QVector>

#include "core_types.h"

namespace sampling {

class RasterReader;
class VectorReader;

class SamplingEngine {
public:
    /**
     * @brief Releases the engine without taking ownership of reader dependencies.
     * @thread_safety Destroy on the thread that owns the bound GDAL-backed readers.
     */
    virtual ~SamplingEngine() = default;
    /**
     * @brief Generates a complete sample set for the configured method.
     * @param samples Receives map-coordinate samples only on success; its prior
     *        contents remain unchanged on validation, cancellation, or sampling failure.
     * @return Success only when the complete requested set is valid.
     * @thread_safety Invoke synchronously on the thread owning the bound readers;
     *                neither the engine nor its dependencies support concurrent use.
     */
    virtual OperationResult Generate(QVector<Sample>* samples) const = 0;

protected:
    /**
     * @brief Binds caller-owned raster/ROI readers and a cancellation probe.
     * @param raster_reader Open classification raster that outlives this engine.
     * @param roi_reader Open study area that outlives this engine.
     * @param cancellation Optional synchronous cancellation callback.
     * @thread_safety Construction and later use must remain on the thread owning
     *                the non-owning GDAL-backed reader dependencies.
     */
    SamplingEngine(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const std::function<bool()>& cancellation = {});

    /**
     * @brief Verifies the non-owning readers and the finite study-area extent.
     * @return Success when both readers are open and the ROI extent is ordered;
     *         otherwise a diagnostic failure.
     * @thread_safety Call only on the reader-owning thread.
     */
    OperationResult ValidateReaders() const;
    /**
     * @brief Queries the optional cancellation callback on the calling thread.
     * @return False when no callback is installed; otherwise the callback result.
     * @thread_safety The callback must be safe to invoke synchronously from the
     *                same worker thread as Generate().
     */
    bool IsCancellationRequested() const;
    /**
     * @brief Converts one finite in-ROI map point into a classified sample.
     * @param x X coordinate in the shared raster/ROI CRS.
     * @param y Y coordinate in the shared raster/ROI CRS.
     * @param sample_id Positive identifier assigned to the sample.
     * @param method Sampling method stored in the sample.
     * @param sample Receives a classified sample or an empty value for an
     *        out-of-raster or NoData point.
     * @return Failure for coordinate conversion or raster errors, leaving @p sample unchanged.
     * @thread_safety Call only on the thread owning @c raster_reader_.
     */
    OperationResult BuildSample(
        double x,
        double y,
        int sample_id,
        SamplingMethod method,
        std::optional<Sample>* sample) const;

    const RasterReader* raster_reader_ = nullptr;
    const VectorReader* roi_reader_ = nullptr;
    std::function<bool()> cancellation_;
};

}  // namespace sampling

#endif  // SRC_CORE_SAMPLING_ENGINE_H_
