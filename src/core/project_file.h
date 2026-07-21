#ifndef SRC_CORE_PROJECT_FILE_H_
#define SRC_CORE_PROJECT_FILE_H_

#include <QJsonObject>
#include <QString>
#include <QVector>

#include "core_types.h"

namespace sampling {

struct ProjectData {
    QString task_name;
    QString raster_path;
    QString roi_path;
    QString sample_path;
    QString report_path;
    SamplingMethod sampling_method = SamplingMethod::kUnknown;
    QJsonObject sampling_parameters;
    QVector<Sample> samples;
};

class ProjectFile {
public:
    static OperationResult SaveJsonObject(
        const QJsonObject& object,
        const QString& file_path);
    static OperationResult LoadJsonObject(
        const QString& file_path,
        QJsonObject* object);
    static OperationResult Save(const ProjectData& project, const QString& file_path);
    static OperationResult Load(const QString& file_path, ProjectData* project);
};

}  // namespace sampling

#endif  // SRC_CORE_PROJECT_FILE_H_
