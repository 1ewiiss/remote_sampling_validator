#include "strata_layer.h"

#include <cmath>
#include <memory>
#include <utility>

#include <gdal_priv.h>

#include "gdal_runtime.h"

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
    const OGRwkbGeometryType geometry_type = wkbFlatten(geometry->getGeometryType());
    if (geometry_type == wkbPolygon) {
        return PolygonContainsOrTouches(static_cast<const OGRPolygon*>(geometry), point);
    }

    const OGRMultiPolygon* multi_polygon = static_cast<const OGRMultiPolygon*>(geometry);
    for (int index = 0; index < multi_polygon->getNumGeometries(); ++index) {
        const OGRGeometry* child_geometry = multi_polygon->getGeometryRef(index);
        if (PolygonContainsOrTouches(static_cast<const OGRPolygon*>(child_geometry), point)) {
            return true;
        }
    }
    return false;
}

}  // namespace

StrataLayer::~StrataLayer() {
    Close();
}

OperationResult StrataLayer::Open(
    const QString& file_path,
    const QString& id_field,
    const QString& target_projection_wkt) {
    if (id_field.trimmed().isEmpty()) {
        return OperationResult::Fail("Stratum ID field is empty");
    }

    EnsureGdalInitialized();
    GDALDataset* dataset = static_cast<GDALDataset*>(GDALOpenEx(
        file_path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY, nullptr, nullptr, nullptr));
    if (dataset == nullptr) {
        return OperationResult::Fail("Cannot open strata vector file: " + file_path);
    }

    OGRLayer* layer = dataset->GetLayer(0);
    if (layer == nullptr) {
        GDALClose(dataset);
        return OperationResult::Fail("Strata vector file has no readable layer: " + file_path);
    }

    const QByteArray id_field_utf8 = id_field.toUtf8();
    const int id_field_index = layer->GetLayerDefn()->GetFieldIndex(id_field_utf8.constData());
    if (id_field_index < 0) {
        GDALClose(dataset);
        return OperationResult::Fail("Stratum ID field does not exist: " + id_field);
    }

    std::unique_ptr<OGRSpatialReference> source_spatial_reference;
    const OGRSpatialReference* layer_spatial_reference = layer->GetSpatialRef();
    if (layer_spatial_reference != nullptr) {
        source_spatial_reference.reset(layer_spatial_reference->Clone());
        source_spatial_reference->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    }

    OGRSpatialReference target_spatial_reference;
    std::unique_ptr<OGRCoordinateTransformation, void (*)(OGRCoordinateTransformation*)> transformation(
        nullptr, OGRCoordinateTransformation::DestroyCT);
    if (!target_projection_wkt.isEmpty()) {
        if (source_spatial_reference == nullptr) {
            GDALClose(dataset);
            return OperationResult::Fail(
                "Strata layer has no source projection for coordinate transformation");
        }
        if (target_spatial_reference.SetFromUserInput(target_projection_wkt.toUtf8().constData())
            != OGRERR_NONE) {
            GDALClose(dataset);
            return OperationResult::Fail("Target projection is invalid");
        }
        target_spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        if (!source_spatial_reference->IsSame(&target_spatial_reference)) {
            transformation.reset(OGRCreateCoordinateTransformation(
                source_spatial_reference.get(), &target_spatial_reference));
            if (transformation == nullptr) {
                GDALClose(dataset);
                return OperationResult::Fail("Cannot create strata coordinate transformation");
            }
        }
    }

    std::vector<Stratum> next_strata;
    layer->ResetReading();
    OGRFeature* feature = nullptr;
    while ((feature = layer->GetNextFeature()) != nullptr) {
        if (!feature->IsFieldSetAndNotNull(id_field_index)) {
            OGRFeature::DestroyFeature(feature);
            DestroyStrata(&next_strata);
            GDALClose(dataset);
            return OperationResult::Fail("A strata feature has no stratum ID");
        }
        const QString stratum_id = QString::fromUtf8(feature->GetFieldAsString(id_field_index)).trimmed();
        if (stratum_id.isEmpty()) {
            OGRFeature::DestroyFeature(feature);
            DestroyStrata(&next_strata);
            GDALClose(dataset);
            return OperationResult::Fail("A strata feature has an empty stratum ID");
        }

        const OGRGeometry* geometry = feature->GetGeometryRef();
        if (geometry == nullptr || geometry->IsEmpty()) {
            OGRFeature::DestroyFeature(feature);
            DestroyStrata(&next_strata);
            GDALClose(dataset);
            return OperationResult::Fail("A strata feature has no geometry");
        }
        const OGRwkbGeometryType geometry_type = wkbFlatten(geometry->getGeometryType());
        if (geometry_type != wkbPolygon && geometry_type != wkbMultiPolygon) {
            OGRFeature::DestroyFeature(feature);
            DestroyStrata(&next_strata);
            GDALClose(dataset);
            return OperationResult::Fail("Strata layer contains a non-polygon geometry");
        }

        OGRGeometry* geometry_clone = geometry->clone();
        if (transformation != nullptr && geometry_clone->transform(transformation.get()) != OGRERR_NONE) {
            OGRGeometryFactory::destroyGeometry(geometry_clone);
            OGRFeature::DestroyFeature(feature);
            DestroyStrata(&next_strata);
            GDALClose(dataset);
            return OperationResult::Fail("Cannot transform strata geometry to target projection");
        }
        next_strata.push_back({stratum_id, geometry_clone});
        OGRFeature::DestroyFeature(feature);
    }

    GDALClose(dataset);
    if (next_strata.empty()) {
        return OperationResult::Fail("Strata layer contains no polygon features");
    }

    DestroyStrata(&strata_);
    strata_ = std::move(next_strata);
    return OperationResult::Ok("Strata layer opened successfully");
}

QString StrataLayer::FindStratumId(double x, double y) const {
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return QString();
    }

    OGRPoint point(x, y);
    for (const Stratum& stratum : strata_) {
        if (GeometryContainsOrTouches(stratum.geometry, &point)) {
            return stratum.id;
        }
    }
    return QString();
}

bool StrataLayer::IsOpen() const {
    return !strata_.empty();
}

void StrataLayer::Close() {
    DestroyStrata(&strata_);
}

void StrataLayer::DestroyStrata(std::vector<Stratum>* strata) {
    for (Stratum& stratum : *strata) {
        OGRGeometryFactory::destroyGeometry(stratum.geometry);
        stratum.geometry = nullptr;
    }
    strata->clear();
}

}  // namespace sampling
