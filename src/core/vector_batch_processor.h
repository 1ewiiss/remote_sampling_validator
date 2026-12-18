#ifndef SRC_CORE_VECTOR_BATCH_PROCESSOR_H_
#define SRC_CORE_VECTOR_BATCH_PROCESSOR_H_

#include <functional>

#include "batch_job.h"

namespace sampling {

// Runs one vector clip, repair, reprojection, or processing request. The
// implementation owns all GDAL handles locally so separate jobs are safe to
// execute on different worker threads.
class VectorBatchProcessor {
public:
    // Resolve a potential format fallback before asking about existing files.
    static OperationResult ResolveOutput(BatchJobRequest* request);

    static BatchJobResult Run(
        const BatchJobRequest& request,
        const BatchCancellationToken& cancellation,
        const std::function<void(const BatchProgress&)>& progress);
};

}  // namespace sampling

#endif  // SRC_CORE_VECTOR_BATCH_PROCESSOR_H_
