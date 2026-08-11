#ifndef SRC_CORE_SAMPLE_CSV_STREAM_H_
#define SRC_CORE_SAMPLE_CSV_STREAM_H_

#include <QByteArray>
#include <QFile>
#include <QSaveFile>
#include <QSet>
#include <QStringList>

#include "core_types.h"

namespace sampling {

// Reads one compatible 11-, 12-, or 18-column sample record at a time.
// The reader owns the input handle but never materializes the complete CSV.
/**
 * @brief Incrementally reads legacy and current sample CSV records.
 *
 * The reader accepts the supported 11-, 12-, and 18-column layouts, preserves
 * quoted CSV fields, and owns its file handle. ReadNext publishes one complete
 * Sample at a time so large files do not need to be retained in memory.
 */
class SampleCsvStreamReader {
public:
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    SampleCsvStreamReader() = default;
    /**
     * @brief Releases resources owned by this instance.
     */
    ~SampleCsvStreamReader();

    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    SampleCsvStreamReader(const SampleCsvStreamReader&) = delete;
    /**
     * @brief Transfers or disables assignment according to the declared ownership contract.
     */
    SampleCsvStreamReader& operator=(const SampleCsvStreamReader&) = delete;

    // Opens and validates the CSV header. A later Open closes any prior input.
    /**
     * @brief Opens requested state and commits the new resource state only on success.
     */
    OperationResult Open(const QString& path);

    // Reads one logical RFC4180 record. At end of file, has_value is false.
    /**
     * @brief Reads next without transferring ownership of caller inputs.
     */
    OperationResult ReadNext(Sample* sample, bool* has_value);

    // Returns the number of successfully parsed data rows for the current or
    // most recently closed input.
    /**
     * @brief Provides the rows_read interface contract.
     */
    qint64 rows_read() const;

    // Releases the input handle without reading any remaining records.
    /**
     * @brief Closes owned resources and resets the object to its empty state.
     */
    void Close();

private:
    /**
     * @brief Reads record without transferring ownership of caller inputs.
     */
    OperationResult ReadRecord(QStringList* fields, bool* has_record);

    QFile file_;
    bool open_ = false;
    bool first_record_ = true;
    bool has_quality_score_ = false;
    bool has_quality_factors_ = false;
    qint64 rows_read_ = 0;
    QSet<int> positive_sample_ids_;
};

// Writes the current 18-column schema one sample at a time. QSaveFile keeps
// the existing destination untouched until Commit succeeds.
/**
 * @brief Streams current-format sample CSV rows to an atomic temporary file.
 *
 * Open and Write never expose a partial final file. Commit flushes and renames
 * the temporary output; Cancel and destruction remove unfinished output.
 */
class SampleCsvStreamWriter {
public:
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    SampleCsvStreamWriter() = default;
    /**
     * @brief Releases resources owned by this instance.
     */
    ~SampleCsvStreamWriter();

    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    SampleCsvStreamWriter(const SampleCsvStreamWriter&) = delete;
    /**
     * @brief Transfers or disables assignment according to the declared ownership contract.
     */
    SampleCsvStreamWriter& operator=(const SampleCsvStreamWriter&) = delete;

    // Opens a transactional output and immediately writes the BOM and header.
    /**
     * @brief Opens requested state and commits the new resource state only on success.
     */
    OperationResult Open(const QString& final_path);

    // Appends one escaped 18-column record without buffering other samples.
    /**
     * @brief Writes requested state using the destination's transactional contract.
     */
    OperationResult Write(const Sample& sample);

    // Atomically replaces the final destination with all written records.
    /**
     * @brief Atomically publishes the temporary output at its final destination.
     */
    OperationResult Commit();

    // Discards uncommitted output and preserves any existing destination.
    /**
     * @brief Requests cancellation of requested state at the next safe observation point.
     */
    void Cancel();

private:
    QSaveFile file_;
    bool open_ = false;
};

}  // namespace sampling

#endif  // SRC_CORE_SAMPLE_CSV_STREAM_H_
