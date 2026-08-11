#ifndef SRC_CORE_CSV_BATCH_PROCESSOR_H_
#define SRC_CORE_CSV_BATCH_PROCESSOR_H_

#include <functional>

#include "batch_job.h"

namespace sampling {

// Streams a compatible sample CSV through coordinate conversion, optional
// study-area filtering, validation, and transactional output.
class CsvBatchProcessor {
public:
    static BatchJobResult Run(
        const BatchJobRequest& request,
        const BatchCancellationToken& cancellation,
        const std::function<void(const BatchProgress&)>& progress);
};

}  // namespace sampling

#endif  // SRC_CORE_CSV_BATCH_PROCESSOR_H_
