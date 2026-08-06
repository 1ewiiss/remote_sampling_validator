#ifndef SRC_CORE_VECTOR_READER_H_
#define SRC_CORE_VECTOR_READER_H_

#include <vector>

#include <ogrsf_frmts.h>

#include <QString>
#include <QStringList>
#include <QVector>

#include "core_types.h"
#include "map_display_types.h"

namespace sampling {

struct VectorExtent {
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
};

struct RoiInfo {
    QString file_path;
    QString layer_name;
    int feature_count = 0;
    QString projection_wkt;
    VectorExtent extent;
};

class VectorReader {
public:
    VectorReader() = default;
    ~VectorReader();

    VectorReader(const VectorReader&) = delete;
    VectorReader& operator=(const VectorReader&) = delete;
    VectorReader(VectorReader&& other) noexcept;
    VectorReader& operator=(VectorReader&& other) noexcept;

    OperationResult OpenRoi(const QString& file_path, const QString& target_projection_wkt = QString());
    OperationResult ReadSamples(
        const QString& file_path,
        QVector<Sample>* samples,
        const QString& target_projection_wkt = QString()) const;
    static OperationResult ReadFieldNames(
        const QString& file_path,
        QStringList* field_names);
    bool Contains(double x, double y) const;
    bool Intersects(const OGRGeometry* geometry) const;
    void Close();

    bool IsOpen() const;
    const RoiInfo& info() const;
    const StudyAreaDisplayData& display_data() const;

private:
    std::vector<OGRGeometry*> geometries_;
    RoiInfo info_;
    StudyAreaDisplayData display_data_;
};

}  // namespace sampling

#endif  // SRC_CORE_VECTOR_READER_H_
