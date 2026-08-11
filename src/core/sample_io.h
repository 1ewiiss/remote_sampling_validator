#ifndef SRC_CORE_SAMPLE_IO_H_
#define SRC_CORE_SAMPLE_IO_H_

#include <QString>
#include <QVector>

#include "core_types.h"

namespace sampling {

class SampleIo {
public:
    // Streams the current 18-column schema to a transactional UTF-8 CSV.
    /**
     * @brief Exports csv to the requested destination.
     */
    static OperationResult ExportCsv(const QVector<Sample>& samples, const QString& file_path);

    // Imports compatible 11-, 12-, or 18-column CSV records transactionally.
    /**
     * @brief Imports csv after format and coordinate validation.
     */
    static OperationResult ImportCsv(const QString& file_path, QVector<Sample>* samples);
};

}  // namespace sampling

#endif  // SRC_CORE_SAMPLE_IO_H_
