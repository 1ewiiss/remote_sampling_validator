#ifndef SRC_CORE_RASTER_BATCH_PROCESSOR_H_
#define SRC_CORE_RASTER_BATCH_PROCESSOR_H_

#include <functional>

#include "batch_job.h"

namespace sampling {

// Runs one raster clip, reprojection, or processing request synchronously.
// Callers may execute Run on a worker thread; progress is reported from that
// same thread and cancellation is observed cooperatively by GDAL Warp.
class RasterBatchProcessor {
public:
    // Executes the request and publishes output only after it can be reopened
    // and validated. A terminal BatchJobResult is returned on every path.
    static BatchJobResult Run(
        const BatchJobRequest& request,
        const BatchCancellationToken& cancellation,
        const std::function<void(const BatchProgress&)>& progress);
};

}  // namespace sampling

#endif  // SRC_CORE_RASTER_BATCH_PROCESSOR_H_
