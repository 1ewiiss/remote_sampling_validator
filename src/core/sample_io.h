#ifndef SRC_CORE_SAMPLE_IO_H_
#define SRC_CORE_SAMPLE_IO_H_

#include <QString>
#include <QVector>

#include "core_types.h"

namespace sampling {

class SampleIo {
public:
    static OperationResult ExportCsv(const QVector<Sample>& samples, const QString& file_path);
    static OperationResult ImportCsv(const QString& file_path, QVector<Sample>* samples);
};

}  // namespace sampling

#endif  // SRC_CORE_SAMPLE_IO_H_
