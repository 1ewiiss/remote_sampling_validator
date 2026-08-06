#ifndef SRC_CORE_CLUSTER_LAYER_H_
#define SRC_CORE_CLUSTER_LAYER_H_

#include <vector>

#include <ogrsf_frmts.h>

#include <QString>
#include <QStringList>

#include "core_types.h"

namespace sampling {

class VectorReader;

struct ClusterExtent {
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
};

class ClusterLayer {
public:
    ClusterLayer() = default;
    ~ClusterLayer();

    ClusterLayer(const ClusterLayer&) = delete;
    ClusterLayer& operator=(const ClusterLayer&) = delete;

    OperationResult Open(
        const QString& file_path,
        const QString& id_field,
        const QString& target_projection_wkt);
    int ClusterCount() const;
    QStringList ClusterIds() const;
    bool Contains(const QString& cluster_id, double x, double y) const;
    bool Intersects(const QString& cluster_id, const VectorReader* roi_reader) const;
    OperationResult GetExtent(
        const QString& cluster_id,
        ClusterExtent* extent) const;
    bool IsOpen() const;
    void Close();

private:
    struct Cluster {
        QString id;
        std::vector<OGRGeometry*> geometries;
        ClusterExtent extent;
    };

    static void DestroyClusters(std::vector<Cluster>* clusters);

    std::vector<Cluster> clusters_;
};

}  // namespace sampling

#endif  // SRC_CORE_CLUSTER_LAYER_H_
