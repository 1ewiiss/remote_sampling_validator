#ifndef SRC_CORE_BATCH_SUMMARY_WRITER_H_
#define SRC_CORE_BATCH_SUMMARY_WRITER_H_

#include <QString>
#include <QVector>

#include "batch_job.h"
#include "core_types.h"

namespace sampling {

// Couples the immutable request metadata with the terminal result written to
// one summary row. Keeping both values avoids losing CRS and operation fields
// that are intentionally absent from BatchJobResult.
struct BatchSummaryEntry {
    BatchJobRequest request;
    BatchJobResult result;
};

class BatchSummaryWriter {
public:
    // Writes an RFC4180-compatible UTF-8 CSV with BOM. QSaveFile publishes the
    // destination only after every row is written and the final commit succeeds.
    /**
     * @brief Writes csv using the destination's transactional contract.
     */
    static OperationResult WriteCsv(
        const QVector<BatchSummaryEntry>& entries,
        const QString& output_path);
};

}  // namespace sampling

#endif  // SRC_CORE_BATCH_SUMMARY_WRITER_H_
