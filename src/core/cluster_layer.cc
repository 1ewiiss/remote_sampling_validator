#include "cluster_layer.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <utility>

#include <gdal_priv.h>

#include "gdal_runtime.h"
#include "vector_reader.h"

namespace sampling {
namespace {

bool PolygonContainsOrTouches(const OGRPolygon* polygon, const OGRPoint* point) {
    const OGRLinearRing* exterior_ring = polygon->getExteriorRing();
    if (exterior_ring == nullptr) {
        return false;
    }
    if (exterior_ring->isPointOnRingBoundary(point)) {
        return true;
    }
    if (!exterior_ring->isPointInRing(point)) {
        return false;
    }
    for (int index = 0; index < polygon->getNumInteriorRings(); ++index) {
        const OGRLinearRing* interior_ring = polygon->getInteriorRing(index);
        if (interior_ring->isPointOnRingBoundary(point)) {
            return true;
        }
        if (interior_ring->isPointInRing(point)) {
            return false;
        }
    }
    return true;
}

bool GeometryContainsOrTouches(const OGRGeometry* geometry, const OGRPoint* point) {
    const OGRwkbGeometryType type = wkbFlatten(geometry->getGeometryType());
    if (type == wkbPolygon) {
        return PolygonContainsOrTouches(static_cast<const OGRPolygon*>(geometry), point);
    }
    const OGRMultiPolygon* multi_polygon =
        static_cast<const OGRMultiPolygon*>(geometry);
    for (int index = 0; index < multi_polygon->getNumGeometries(); ++index) {
        const OGRGeometry* child = multi_polygon->getGeometryRef(index);
        if (PolygonContainsOrTouches(static_cast<const OGRPolygon*>(child), point)) {
            return true;
        }
    }
    return false;
}

}  // namespace

ClusterLayer::~ClusterLayer() {
    Close();
}

OperationResult ClusterLayer::Open(
    const QString& file_path,
    const QString& id_field,
    const QString& target_projection_wkt) {
    if (id_field.trimmed().isEmpty()) {
        return OperationResult::Fail("Cluster ID field is empty");
    }

    EnsureGdalInitialized();
    GDALDataset* dataset = static_cast<GDALDataset*>(GDALOpenEx(
        file_path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY,
        nullptr, nullptr, nullptr));
    if (dataset == nullptr) {
        return OperationResult::Fail("Cannot open cluster vector file: " + file_path);
    }
    OGRLayer* layer = dataset->GetLayer(0);
    if (layer == nullptr) {
        GDALClose(dataset);
        return OperationResult::Fail("Cluster vector file has no readable layer");
    }
    const int id_field_index = layer->GetLayerDefn()->GetFieldIndex(
        id_field.toUtf8().constData());
    if (id_field_index < 0) {
        GDALClose(dataset);
        return OperationResult::Fail("Cluster ID field does not exist: " + id_field);
    }

    std::unique_ptr<OGRSpatialReference> source_spatial_reference;
    const OGRSpatialReference* layer_spatial_reference = layer->GetSpatialRef();
    if (layer_spatial_reference != nullptr) {
        source_spatial_reference.reset(layer_spatial_reference->Clone());
        source_spatial_reference->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    }
    OGRSpatialReference target_spatial_reference;
    std::unique_ptr<OGRCoordinateTransformation, void (*)(OGRCoordinateTransformation*)>
        transformation(nullptr, OGRCoordinateTransformation::DestroyCT);
    if (!target_projection_wkt.isEmpty()) {
        if (source_spatial_reference == nullptr) {
            GDALClose(dataset);
            return OperationResult::Fail(
                "Cluster layer has no source projection for coordinate transformation");
        }
        if (target_spatial_reference.SetFromUserInput(
                target_projection_wkt.toUtf8().constData()) != OGRERR_NONE) {
            GDALClose(dataset);
            return OperationResult::Fail("Target projection is invalid");
        }
        target_spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        if (!source_spatial_reference->IsSame(&target_spatial_reference)) {
            transformation.reset(OGRCreateCoordinateTransformation(
                source_spatial_reference.get(), &target_spatial_reference));
            if (transformation == nullptr) {
                GDALClose(dataset);
                return OperationResult::Fail(
                    "Cannot create cluster coordinate transformation");
            }
        }
    }

    std::vector<Cluster> next_clusters;
    std::map<QString, std::size_t> cluster_indexes;
    layer->ResetReading();
    OGRFeature* feature = nullptr;
    while ((feature = layer->GetNextFeature()) != nullptr) {
        if (!feature->IsFieldSetAndNotNull(id_field_index)) {
            OGRFeature::DestroyFeature(feature);
            DestroyClusters(&next_clusters);
            GDALClose(dataset);
            return OperationResult::Fail("A cluster feature has no cluster ID");
        }
        const QString cluster_id =
            QString::fromUtf8(feature->GetFieldAsString(id_field_index)).trimmed();
        const OGRGeometry* geometry = feature->GetGeometryRef();
        const OGRwkbGeometryType type = geometry == nullptr
                                            ? wkbUnknown
                                            : wkbFlatten(geometry->getGeometryType());
        if (cluster_id.isEmpty() || geometry == nullptr || geometry->IsEmpty()
            || (type != wkbPolygon && type != wkbMultiPolygon)) {
            OGRFeature::DestroyFeature(feature);
            DestroyClusters(&next_clusters);
            GDALClose(dataset);
            return OperationResult::Fail("A cluster feature has invalid ID or geometry");
        }
        OGRGeometry* geometry_clone = geometry->clone();
        if (transformation != nullptr
            && geometry_clone->transform(transformation.get()) != OGRERR_NONE) {
            OGRGeometryFactory::destroyGeometry(geometry_clone);
            OGRFeature::DestroyFeature(feature);
            DestroyClusters(&next_clusters);
            GDALClose(dataset);
            return OperationResult::Fail(
                "Cannot transform cluster geometry to target projection");
        }
        OGREnvelope envelope;
        geometry_clone->getEnvelope(&envelope);
        auto iterator = cluster_indexes.find(cluster_id);
        if (iterator == cluster_indexes.end()) {
            Cluster cluster;
            cluster.id = cluster_id;
            cluster.geometries.push_back(geometry_clone);
            cluster.extent = {envelope.MinX, envelope.MinY, envelope.MaxX, envelope.MaxY};
            cluster_indexes.emplace(cluster_id, next_clusters.size());
            next_clusters.push_back(std::move(cluster));
        } else {
            Cluster& cluster = next_clusters[iterator->second];
            cluster.geometries.push_back(geometry_clone);
            cluster.extent.min_x = std::min(cluster.extent.min_x, envelope.MinX);
            cluster.extent.min_y = std::min(cluster.extent.min_y, envelope.MinY);
            cluster.extent.max_x = std::max(cluster.extent.max_x, envelope.MaxX);
            cluster.extent.max_y = std::max(cluster.extent.max_y, envelope.MaxY);
        }
        OGRFeature::DestroyFeature(feature);
    }
    GDALClose(dataset);
    if (next_clusters.empty()) {
        return OperationResult::Fail("Cluster layer contains no polygon features");
    }
    DestroyClusters(&clusters_);
    clusters_ = std::move(next_clusters);
    cluster_indexes_ = std::move(cluster_indexes);
    return OperationResult::Ok("Cluster layer opened successfully");
}

int ClusterLayer::ClusterCount() const {
    return static_cast<int>(clusters_.size());
}

QStringList ClusterLayer::ClusterIds() const {
    QStringList ids;
    ids.reserve(ClusterCount());
    for (const Cluster& cluster : clusters_) {
        ids.push_back(cluster.id);
    }
    return ids;
}

bool ClusterLayer::Contains(const QString& cluster_id, double x, double y) const {
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return false;
    }
    OGRPoint point(x, y);
    const auto iterator = cluster_indexes_.find(cluster_id);
    if (iterator == cluster_indexes_.end()) {
        return false;
    }
    const Cluster& cluster = clusters_[iterator->second];
    for (const OGRGeometry* geometry : cluster.geometries) {
        if (GeometryContainsOrTouches(geometry, &point)) {
            return true;
        }
    }
    return false;
}

bool ClusterLayer::Intersects(
    const QString& cluster_id,
    const VectorReader* roi_reader) const {
    if (roi_reader == nullptr || !roi_reader->IsOpen()) {
        return false;
    }
    const auto iterator = cluster_indexes_.find(cluster_id);
    if (iterator == cluster_indexes_.end()) {
        return false;
    }
    const Cluster& cluster = clusters_[iterator->second];
    for (const OGRGeometry* geometry : cluster.geometries) {
        if (roi_reader->Intersects(geometry)) {
            return true;
        }
    }
    return false;
}

OperationResult ClusterLayer::GetExtent(
    const QString& cluster_id,
    ClusterExtent* extent) const {
    if (extent == nullptr) {
        return OperationResult::Fail("Cluster extent output is null");
    }
    const auto iterator = cluster_indexes_.find(cluster_id);
    if (iterator == cluster_indexes_.end()) {
        return OperationResult::Fail("Cluster ID does not exist: " + cluster_id);
    }
    *extent = clusters_[iterator->second].extent;
    return OperationResult::Ok();
}

bool ClusterLayer::IsOpen() const {
    return !clusters_.empty();
}

void ClusterLayer::Close() {
    DestroyClusters(&clusters_);
    cluster_indexes_.clear();
}

void ClusterLayer::DestroyClusters(std::vector<Cluster>* clusters) {
    for (Cluster& cluster : *clusters) {
        for (OGRGeometry*& geometry : cluster.geometries) {
            OGRGeometryFactory::destroyGeometry(geometry);
            geometry = nullptr;
        }
        cluster.geometries.clear();
    }
    clusters->clear();
}

}  // namespace sampling
