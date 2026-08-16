#include "strata_layer.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include <gdal_priv.h>
#include <cpl_quad_tree.h>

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

struct StrataLayer::SpatialIndex {
    struct Entry {
        std::size_t stratum_index = 0;
        CPLRectObj bounds{};
    };

    ~SpatialIndex() {
        if (tree != nullptr) {
            CPLQuadTreeDestroy(tree);
        }
    }

    static void GetBounds(const void* item, CPLRectObj* bounds) {
        *bounds = static_cast<const Entry*>(item)->bounds;
    }

    static std::unique_ptr<SpatialIndex> Build(
        const std::vector<Stratum>& strata) {
        auto result = std::make_unique<SpatialIndex>();
        CPLRectObj global_bounds{};
        bool has_bounds = false;
        for (std::size_t index = 0; index < strata.size(); ++index) {
            OGREnvelope envelope;
            strata[index].geometry->getEnvelope(&envelope);
            auto entry = std::make_unique<Entry>();
            entry->stratum_index = index;
            entry->bounds = {
                envelope.MinX, envelope.MinY, envelope.MaxX, envelope.MaxY};
            if (!has_bounds) {
                global_bounds = entry->bounds;
                has_bounds = true;
            } else {
                global_bounds.minx = std::min(global_bounds.minx, entry->bounds.minx);
                global_bounds.miny = std::min(global_bounds.miny, entry->bounds.miny);
                global_bounds.maxx = std::max(global_bounds.maxx, entry->bounds.maxx);
                global_bounds.maxy = std::max(global_bounds.maxy, entry->bounds.maxy);
            }
            result->entries.push_back(std::move(entry));
        }
        if (!has_bounds) {
            return nullptr;
        }
        result->tree = CPLQuadTreeCreate(&global_bounds, &SpatialIndex::GetBounds);
        if (result->tree == nullptr) {
            return nullptr;
        }
        CPLQuadTreeSetBucketCapacity(result->tree, 8);
        for (const std::unique_ptr<Entry>& entry : result->entries) {
            CPLQuadTreeInsert(result->tree, entry.get());
        }
        return result;
    }

    std::vector<std::unique_ptr<Entry>> entries;
    CPLQuadTree* tree = nullptr;
};

StrataLayer::StrataLayer() = default;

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

    std::unique_ptr<SpatialIndex> next_spatial_index =
        SpatialIndex::Build(next_strata);
    if (next_spatial_index == nullptr) {
        DestroyStrata(&next_strata);
        return OperationResult::Fail("Cannot create strata spatial index");
    }

    spatial_index_.reset();
    DestroyStrata(&strata_);
    strata_ = std::move(next_strata);
    spatial_index_ = std::move(next_spatial_index);
    exact_geometry_checks_ = 0;
    return OperationResult::Ok("Strata layer opened successfully");
}

QString StrataLayer::FindStratumId(double x, double y) const {
    if (spatial_index_ == nullptr || spatial_index_->tree == nullptr
        || !std::isfinite(x) || !std::isfinite(y)) {
        return QString();
    }

    OGRPoint point(x, y);
    const CPLRectObj query{x, y, x, y};
    int candidate_count = 0;
    void** candidates =
        CPLQuadTreeSearch(spatial_index_->tree, &query, &candidate_count);
    std::vector<const SpatialIndex::Entry*> ordered_candidates;
    ordered_candidates.reserve(static_cast<std::size_t>(candidate_count));
    for (int index = 0; index < candidate_count; ++index) {
        ordered_candidates.push_back(
            static_cast<const SpatialIndex::Entry*>(candidates[index]));
    }
    CPLFree(candidates);
    // Quadtree search order is unspecified; source order defines overlap precedence.
    std::sort(
        ordered_candidates.begin(), ordered_candidates.end(),
        [](const SpatialIndex::Entry* left, const SpatialIndex::Entry* right) {
            return left->stratum_index < right->stratum_index;
        });
    for (const SpatialIndex::Entry* entry : ordered_candidates) {
        const Stratum& stratum = strata_[entry->stratum_index];
        ++exact_geometry_checks_;
        if (GeometryContainsOrTouches(stratum.geometry, &point)) {
            return stratum.id;
        }
    }
    return QString();
}

void StrataLayer::ResetExactGeometryChecks() const {
    exact_geometry_checks_ = 0;
}

qint64 StrataLayer::ExactGeometryChecks() const {
    return exact_geometry_checks_;
}

bool StrataLayer::IsOpen() const {
    return !strata_.empty();
}

void StrataLayer::Close() {
    spatial_index_.reset();
    DestroyStrata(&strata_);
    exact_geometry_checks_ = 0;
}

void StrataLayer::DestroyStrata(std::vector<Stratum>* strata) {
    for (Stratum& stratum : *strata) {
        OGRGeometryFactory::destroyGeometry(stratum.geometry);
        stratum.geometry = nullptr;
    }
    strata->clear();
}

}  // namespace sampling
