#ifndef SRC_CORE_REPORT_EXPORTER_H_
#define SRC_CORE_REPORT_EXPORTER_H_

#include <QString>
#include <QVector>

#include "core_types.h"

namespace sampling {

class ReportExporter {
public:
    static OperationResult ExportCsv(
        const AccuracyReport& report,
        const QString& file_path);
    static OperationResult ExportSampleDetailsCsv(
        const QVector<Sample>& samples,
        const QString& file_path);
};

}  // namespace sampling

#endif  // SRC_CORE_REPORT_EXPORTER_H_
