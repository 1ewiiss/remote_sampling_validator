#include "vector_reader.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include <cpl_conv.h>
#include <cpl_quad_tree.h>
#include <gdal_alg.h>
#include <gdal_priv.h>

#include "gdal_runtime.h"
#include "raster_reader.h"

namespace sampling {
namespace {

void DestroyGeometries(std::vector<OGRGeometry*>* geometries) {
    for (OGRGeometry* geometry : *geometries) {
        OGRGeometryFactory::destroyGeometry(geometry);
    }
    geometries->clear();
}

QString ExportProjection(const OGRSpatialReference* spatial_reference) {
    if (spatial_reference == nullptr) {
        return QString();
    }

    char* projection_wkt = nullptr;
    if (spatial_reference->exportToWkt(&projection_wkt) != OGRERR_NONE) {
        return QString();
    }

    const QString projection = QString::fromUtf8(projection_wkt);
    CPLFree(projection_wkt);
    return projection;
}

OperationResult ConvertRing(
    const OGRLinearRing* source_ring,
    MapRing* output_ring) {
    if (source_ring == nullptr ||
        output_ring == nullptr) {
        return OperationResult::Fail(
            "ROI ring is null");
    }

    int point_count =
        source_ring->getNumPoints();

    if (point_count >= 2) {
        const int last_index =
            point_count - 1;

        if (source_ring->getX(0) ==
            source_ring->getX(last_index) &&
            source_ring->getY(0) ==
            source_ring->getY(last_index)) {
            --point_count;
        }
    }

    if (point_count < 3) {
        return OperationResult::Fail(
            "ROI ring contains fewer than three points");
    }

    MapRing next_ring;
    next_ring.points.reserve(point_count);

    for (int index = 0;
        index < point_count;
        ++index) {
        const double x =
            source_ring->getX(index);

        const double y =
            source_ring->getY(index);

        if (!std::isfinite(x) ||
            !std::isfinite(y)) {
            return OperationResult::Fail(
                "ROI ring contains a non-finite coordinate");
        }

        next_ring.points.append(
            QPointF(x, y));
    }

    *output_ring = std::move(next_ring);
    return OperationResult::Ok();
}

OperationResult AppendPolygon(
    const OGRPolygon* source_polygon,
    QVector<MapPolygon>* output_polygons) {
    if (source_polygon == nullptr ||
        output_polygons == nullptr) {
        return OperationResult::Fail(
            "ROI polygon output is null");
    }

    MapPolygon next_polygon;

    OperationResult convert_result =
        ConvertRing(
            source_polygon->getExteriorRing(),
            &next_polygon.exterior_ring);

    if (!convert_result.ok) {
        return convert_result;
    }

    const int interior_ring_count =
        source_polygon->getNumInteriorRings();

    next_polygon.interior_rings.reserve(
        interior_ring_count);

    for (int index = 0;
        index < interior_ring_count;
        ++index) {
        MapRing interior_ring;

        convert_result =
            ConvertRing(
                source_polygon->
                getInteriorRing(index),
                &interior_ring);

        if (!convert_result.ok) {
            return convert_result;
        }

        next_polygon.interior_rings.append(
            std::move(interior_ring));
    }

    output_polygons->append(
        std::move(next_polygon));

    return OperationResult::Ok();
}

OperationResult AppendGeometry(
    const OGRGeometry* geometry,
    QVector<MapPolygon>* output_polygons) {
    if (geometry == nullptr ||
        output_polygons == nullptr) {
        return OperationResult::Fail(
            "ROI display geometry is null");
    }

    const OGRwkbGeometryType geometry_type =
        wkbFlatten(
            geometry->getGeometryType());

    if (geometry_type == wkbPolygon) {
        return AppendPolygon(
            static_cast<const OGRPolygon*>(
                geometry),
            output_polygons);
    }

    if (geometry_type == wkbMultiPolygon) {
        const auto* multi_polygon =
            static_cast<
            const OGRMultiPolygon*>(
                geometry);

        for (int index = 0;
            index <
            multi_polygon->
            getNumGeometries();
            ++index) {
            const OGRGeometry* child_geometry =
                multi_polygon->
                getGeometryRef(index);

            if (child_geometry == nullptr ||
                wkbFlatten(
                    child_geometry->
                    getGeometryType()) !=
                wkbPolygon) {
                return OperationResult::Fail(
                    "ROI multipolygon contains an invalid child geometry");
            }

            const OperationResult append_result =
                AppendPolygon(
                    static_cast<
                    const OGRPolygon*>(
                        child_geometry),
                    output_polygons);

            if (!append_result.ok) {
                return append_result;
            }
        }

        return OperationResult::Ok();
    }

    return OperationResult::Fail(
        "ROI display geometry is not a polygon");
}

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
    if (wkbFlatten(geometry->getGeometryType()) == wkbPolygon) {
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

bool ReadIntegerField(const OGRFeature* feature, const char* field_name, int* value) {
    const int field_index = feature->GetFieldIndex(field_name);
    if (field_index < 0 || !feature->IsFieldSetAndNotNull(field_index)) {
        return false;
    }
    *value = feature->GetFieldAsInteger(field_index);
    return true;
}

bool ReadStringField(const OGRFeature* feature, const char* field_name, QString* value) {
    const int field_index = feature->GetFieldIndex(field_name);
    if (field_index < 0 || !feature->IsFieldSetAndNotNull(field_index)) {
        return false;
    }
    *value = QString::fromUtf8(feature->GetFieldAsString(field_index));
    return true;
}

}  // namespace

struct VectorReader::SpatialIndex {
    struct Entry {
        OGRGeometry* geometry = nullptr;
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
        const std::vector<OGRGeometry*>& geometries) {
        auto result = std::make_unique<SpatialIndex>();
        CPLRectObj global_bounds{};
        bool has_bounds = false;
        for (OGRGeometry* geometry : geometries) {
            OGREnvelope envelope;
            geometry->getEnvelope(&envelope);
            auto entry = std::make_unique<Entry>();
            entry->geometry = geometry;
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

VectorReader::VectorReader() = default;

VectorReader::~VectorReader() {
    Close();
}

bool PolygonStrictlyContains(const OGRPolygon* polygon, const OGRPoint* point) {
    const OGRLinearRing* exterior_ring = polygon->getExteriorRing();
    if (exterior_ring == nullptr
        || exterior_ring->isPointOnRingBoundary(point)
        || !exterior_ring->isPointInRing(point)) {
        return false;
    }
    for (int index = 0; index < polygon->getNumInteriorRings(); ++index) {
        const OGRLinearRing* interior_ring = polygon->getInteriorRing(index);
        if (interior_ring->isPointOnRingBoundary(point)
            || interior_ring->isPointInRing(point)) {
            return false;
        }
    }
    return true;
}

long double Orientation(
    double ax, double ay, double bx, double by, double cx, double cy) {
    return static_cast<long double>(bx - ax) * (cy - ay)
           - static_cast<long double>(by - ay) * (cx - ax);
}

bool SegmentsProperlyCross(
    double a1x, double a1y, double a2x, double a2y,
    double b1x, double b1y, double b2x, double b2y) {
    const long double first = Orientation(a1x, a1y, a2x, a2y, b1x, b1y);
    const long double second = Orientation(a1x, a1y, a2x, a2y, b2x, b2y);
    const long double third = Orientation(b1x, b1y, b2x, b2y, a1x, a1y);
    const long double fourth = Orientation(b1x, b1y, b2x, b2y, a2x, a2y);
    return ((first > 0.0L && second < 0.0L)
            || (first < 0.0L && second > 0.0L))
           && ((third > 0.0L && fourth < 0.0L)
               || (third < 0.0L && fourth > 0.0L));
}

const OGRLinearRing* BoundaryRing(const OGRPolygon* polygon, int index) {
    return index == 0
               ? polygon->getExteriorRing()
               : polygon->getInteriorRing(index - 1);
}

bool PolygonHasVertexInside(
    const OGRPolygon* source,
    const OGRPolygon* target) {
    const OGRLinearRing* ring = source->getExteriorRing();
    if (ring == nullptr) {
        return false;
    }
    const int point_count = ring->getNumPoints();
    for (int index = 0; index < point_count - 1; ++index) {
        OGRPoint point(ring->getX(index), ring->getY(index));
        if (PolygonStrictlyContains(target, &point)) {
            return true;
        }
    }
    return false;
}

bool PolygonBoundariesProperlyCross(
    const OGRPolygon* first,
    const OGRPolygon* second) {
    const int first_ring_count = first->getNumInteriorRings() + 1;
    const int second_ring_count = second->getNumInteriorRings() + 1;
    for (int first_ring_index = 0;
         first_ring_index < first_ring_count;
         ++first_ring_index) {
        const OGRLinearRing* first_ring =
            BoundaryRing(first, first_ring_index);
        if (first_ring == nullptr) {
            continue;
        }
        for (int second_ring_index = 0;
             second_ring_index < second_ring_count;
             ++second_ring_index) {
            const OGRLinearRing* second_ring =
                BoundaryRing(second, second_ring_index);
            if (second_ring == nullptr) {
                continue;
            }
            for (int first_index = 0;
                 first_index < first_ring->getNumPoints() - 1;
                 ++first_index) {
                for (int second_index = 0;
                     second_index < second_ring->getNumPoints() - 1;
                     ++second_index) {
                    if (SegmentsProperlyCross(
                            first_ring->getX(first_index),
                            first_ring->getY(first_index),
                            first_ring->getX(first_index + 1),
                            first_ring->getY(first_index + 1),
                            second_ring->getX(second_index),
                            second_ring->getY(second_index),
                            second_ring->getX(second_index + 1),
                            second_ring->getY(second_index + 1))) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

bool PolygonHasSharedInteriorProbe(
    const OGRPolygon* first,
    const OGRPolygon* second) {
    const OGRLinearRing* ring = first->getExteriorRing();
    if (ring == nullptr) {
        return false;
    }
    OGREnvelope envelope;
    first->getEnvelope(&envelope);
    const double scale = std::max(
        envelope.MaxX - envelope.MinX,
        envelope.MaxY - envelope.MinY);
    if (!(scale > 0.0)) {
        return false;
    }
    const double offset = scale * 1e-8;
    for (int index = 0; index < ring->getNumPoints() - 1; ++index) {
        const double start_x = ring->getX(index);
        const double start_y = ring->getY(index);
        const double delta_x = ring->getX(index + 1) - start_x;
        const double delta_y = ring->getY(index + 1) - start_y;
        const double length = std::hypot(delta_x, delta_y);
        if (!(length > 0.0)) {
            continue;
        }
        const double midpoint_x = start_x + delta_x * 0.5;
        const double midpoint_y = start_y + delta_y * 0.5;
        for (double direction : {-1.0, 1.0}) {
            OGRPoint probe(
                midpoint_x + direction * (-delta_y / length) * offset,
                midpoint_y + direction * (delta_x / length) * offset);
            if (PolygonStrictlyContains(first, &probe)
                && PolygonStrictlyContains(second, &probe)) {
                return true;
            }
        }
    }
    return false;
}

bool PolygonsHavePositiveAreaOverlap(
    const OGRPolygon* first,
    const OGRPolygon* second) {
    OGREnvelope first_envelope;
    OGREnvelope second_envelope;
    first->getEnvelope(&first_envelope);
    second->getEnvelope(&second_envelope);
    if (std::max(first_envelope.MinX, second_envelope.MinX)
            >= std::min(first_envelope.MaxX, second_envelope.MaxX)
        || std::max(first_envelope.MinY, second_envelope.MinY)
               >= std::min(first_envelope.MaxY, second_envelope.MaxY)) {
        return false;
    }
    return PolygonHasVertexInside(first, second)
           || PolygonHasVertexInside(second, first)
           || PolygonBoundariesProperlyCross(first, second)
           || PolygonHasSharedInteriorProbe(first, second)
           || PolygonHasSharedInteriorProbe(second, first);
}

int PolygonCount(const OGRGeometry* geometry) {
    return wkbFlatten(geometry->getGeometryType()) == wkbPolygon
               ? 1
               : static_cast<const OGRMultiPolygon*>(geometry)
                     ->getNumGeometries();
}

const OGRPolygon* PolygonAt(const OGRGeometry* geometry, int index) {
    if (wkbFlatten(geometry->getGeometryType()) == wkbPolygon) {
        return static_cast<const OGRPolygon*>(geometry);
    }
    return static_cast<const OGRPolygon*>(
        static_cast<const OGRMultiPolygon*>(geometry)->getGeometryRef(index));
}

bool GeometriesHavePositiveAreaOverlap(
    const OGRGeometry* first,
    const OGRGeometry* second) {
    for (int first_index = 0;
         first_index < PolygonCount(first);
         ++first_index) {
        for (int second_index = 0;
             second_index < PolygonCount(second);
             ++second_index) {
            if (PolygonsHavePositiveAreaOverlap(
                    PolygonAt(first, first_index),
                    PolygonAt(second, second_index))) {
                return true;
            }
        }
    }
    return false;
}

bool IsKnownSamplingMethod(const QString& text) {
    return text == "unknown" || text == "simple_random" || text == "systematic"
           || text == "stratified" || text == "cluster";
}

bool IsKnownReviewStatus(const QString& text) {
    return text == "Pending" || text == "Accepted"
           || text == "Rejected" || text == "Uncertain";
}

bool IsKnownQualityLevel(const QString& text) {
    return text == "A" || text == "B" || text == "C" || text == "D" || text == "E";
}

OperationResult InvalidEnumResult(
    const OGRFeature* feature,
    int feature_number,
    const char* field_name,
    const QString& value) {
    return OperationResult::Fail(
        QString("Sample feature %1 (FID %2) has invalid %3 value '%4'")
            .arg(feature_number)
            .arg(feature->GetFID())
            .arg(field_name)
            .arg(value));
}

VectorReader::VectorReader(VectorReader&& other) noexcept
    : geometries_(std::move(other.geometries_)),
      spatial_index_(std::move(other.spatial_index_)),
      exact_geometry_checks_(other.exact_geometry_checks_),
      info_(std::move(other.info_)),
      display_data_(std::move(other.display_data_)) {
    other.geometries_.clear();
    other.exact_geometry_checks_ = 0;
    other.info_ = RoiInfo();
    other.display_data_ = StudyAreaDisplayData();
}

VectorReader& VectorReader::operator=(VectorReader&& other) noexcept {
    if (this != &other) {
        Close();
        geometries_ = std::move(other.geometries_);
        spatial_index_ = std::move(other.spatial_index_);
        exact_geometry_checks_ = other.exact_geometry_checks_;
        info_ = std::move(other.info_);
        display_data_ = std::move(other.display_data_);
        other.geometries_.clear();
        other.exact_geometry_checks_ = 0;
        other.info_ = RoiInfo();
        other.display_data_ = StudyAreaDisplayData();
    }
    return *this;
}

OperationResult VectorReader::ReadFieldNames(
    const QString& file_path,
    QStringList* field_names) {
    if (field_names == nullptr) {
        return OperationResult::Fail("Vector field output is null");
    }

    EnsureGdalInitialized();
    GDALDataset* dataset = static_cast<GDALDataset*>(GDALOpenEx(
        file_path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY,
        nullptr, nullptr, nullptr));
    if (dataset == nullptr) {
        return OperationResult::Fail("Cannot open vector file: " + file_path);
    }
    OGRLayer* layer = dataset->GetLayer(0);
    if (layer == nullptr) {
        GDALClose(dataset);
        return OperationResult::Fail("Vector file has no readable layer: " + file_path);
    }

    QStringList next_field_names;
    const OGRFeatureDefn* definition = layer->GetLayerDefn();
    for (int index = 0; index < definition->GetFieldCount(); ++index) {
        const OGRFieldDefn* field = definition->GetFieldDefn(index);
        if (field != nullptr) {
            next_field_names.push_back(QString::fromUtf8(field->GetNameRef()));
        }
    }
    GDALClose(dataset);
    *field_names = std::move(next_field_names);
    return OperationResult::Ok("Vector fields read successfully");
}

OperationResult VectorReader::OpenRoi(const QString& file_path, const QString& target_projection_wkt) {
    Close();

    EnsureGdalInitialized();
    GDALDataset* dataset = static_cast<GDALDataset*>(GDALOpenEx(
        file_path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY, nullptr, nullptr, nullptr));
    if (dataset == nullptr) {
        return OperationResult::Fail("Cannot open ROI vector file: " + file_path);
    }

    OGRLayer* layer = dataset->GetLayer(0);
    if (layer == nullptr) {
        GDALClose(dataset);
        return OperationResult::Fail("ROI vector file has no readable layer: " + file_path);
    }

    const OGRSpatialReference* layer_spatial_reference = layer->GetSpatialRef();
    std::unique_ptr<OGRSpatialReference> source_spatial_reference;
    if (layer_spatial_reference != nullptr) {
        source_spatial_reference.reset(layer_spatial_reference->Clone());
        source_spatial_reference->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    }

    OGRSpatialReference target_spatial_reference;
    std::unique_ptr<OGRCoordinateTransformation, void (*)(OGRCoordinateTransformation*)> transformation(
        nullptr, OGRCoordinateTransformation::DestroyCT);
    QString output_projection_wkt = ExportProjection(source_spatial_reference.get());
    if (!target_projection_wkt.isEmpty()) {
        if (source_spatial_reference == nullptr) {
            GDALClose(dataset);
            return OperationResult::Fail("ROI layer has no source projection for coordinate transformation");
        }
        if (target_spatial_reference.SetFromUserInput(target_projection_wkt.toUtf8().constData()) != OGRERR_NONE) {
            GDALClose(dataset);
            return OperationResult::Fail("Target projection is invalid");
        }
        target_spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);

        output_projection_wkt = ExportProjection(&target_spatial_reference);
        if (!source_spatial_reference->IsSame(&target_spatial_reference)) {
            transformation.reset(OGRCreateCoordinateTransformation(
                source_spatial_reference.get(), &target_spatial_reference));
            if (transformation == nullptr) {
                GDALClose(dataset);
                return OperationResult::Fail("Cannot create ROI coordinate transformation");
            }
        }
    }

    std::vector<OGRGeometry*> next_geometries;
    layer->ResetReading();
    OGRFeature* feature = nullptr;
    while ((feature = layer->GetNextFeature()) != nullptr) {
        const OGRGeometry* geometry = feature->GetGeometryRef();
        if (geometry == nullptr || geometry->IsEmpty()) {
            OGRFeature::DestroyFeature(feature);
            DestroyGeometries(&next_geometries);
            GDALClose(dataset);
            return OperationResult::Fail("ROI feature has no geometry");
        }

        const OGRwkbGeometryType geometry_type = wkbFlatten(geometry->getGeometryType());
        if (geometry_type != wkbPolygon && geometry_type != wkbMultiPolygon) {
            OGRFeature::DestroyFeature(feature);
            DestroyGeometries(&next_geometries);
            GDALClose(dataset);
            return OperationResult::Fail("ROI layer contains a non-polygon geometry");
        }

        OGRGeometry* geometry_clone = geometry->clone();
        if (transformation != nullptr && geometry_clone->transform(transformation.get()) != OGRERR_NONE) {
            OGRGeometryFactory::destroyGeometry(geometry_clone);
            OGRFeature::DestroyFeature(feature);
            DestroyGeometries(&next_geometries);
            GDALClose(dataset);
            return OperationResult::Fail("Cannot transform ROI geometry to target projection");
        }
        next_geometries.push_back(geometry_clone);
        OGRFeature::DestroyFeature(feature);
    }

    if (next_geometries.empty()) {
        GDALClose(dataset);
        return OperationResult::Fail("ROI layer contains no polygon geometry");
    }

    RoiInfo next_info;
    next_info.file_path = file_path;
    next_info.layer_name = QString::fromUtf8(layer->GetName());
    next_info.feature_count = static_cast<int>(next_geometries.size());
    next_info.projection_wkt = output_projection_wkt;

    OGREnvelope envelope;
    next_geometries.front()->getEnvelope(
        &envelope);

    next_info.extent.min_x = envelope.MinX;
    next_info.extent.min_y = envelope.MinY;
    next_info.extent.max_x = envelope.MaxX;
    next_info.extent.max_y = envelope.MaxY;

    for (std::size_t index = 1;
        index < next_geometries.size();
        ++index) {
        next_geometries[index]->getEnvelope(
            &envelope);

        next_info.extent.min_x =
            std::min(
                next_info.extent.min_x,
                envelope.MinX);

        next_info.extent.min_y =
            std::min(
                next_info.extent.min_y,
                envelope.MinY);

        next_info.extent.max_x =
            std::max(
                next_info.extent.max_x,
                envelope.MaxX);

        next_info.extent.max_y =
            std::max(
                next_info.extent.max_y,
                envelope.MaxY);
    }

    StudyAreaDisplayData next_display_data;

    for (const OGRGeometry* geometry :
        next_geometries) {
        const OperationResult append_result =
            AppendGeometry(
                geometry,
                &next_display_data.polygons);

        if (!append_result.ok) {
            DestroyGeometries(
                &next_geometries);
            GDALClose(dataset);
            return append_result;
        }
    }

    if (next_display_data.polygons.isEmpty()) {
        DestroyGeometries(
            &next_geometries);
        GDALClose(dataset);

        return OperationResult::Fail(
            "ROI contains no display polygons");
    }

    next_display_data.extent = {
        next_info.extent.min_x,
        next_info.extent.min_y,
        next_info.extent.max_x,
        next_info.extent.max_y,
    };

    next_display_data.coordinate_system =
        next_info.projection_wkt;

    GDALClose(dataset);

    // Build against stable heap-owned geometry addresses before publishing the
    // new ROI, so an index allocation failure cannot leave partial live state.
    std::unique_ptr<SpatialIndex> next_spatial_index =
        SpatialIndex::Build(next_geometries);
    if (next_spatial_index == nullptr) {
        DestroyGeometries(&next_geometries);
        return OperationResult::Fail("Cannot create ROI spatial index");
    }

    geometries_ = std::move(next_geometries);
    spatial_index_ = std::move(next_spatial_index);
    exact_geometry_checks_ = 0;

    info_ =
        std::move(next_info);

    display_data_ =
        std::move(next_display_data);

    return OperationResult::Ok(
        "ROI opened successfully");
}

OperationResult VectorReader::ReadSamples(
    const QString& file_path,
    QVector<Sample>* samples,
    const QString& target_projection_wkt) const {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }

    EnsureGdalInitialized();
    GDALDataset* dataset = static_cast<GDALDataset*>(GDALOpenEx(
        file_path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY, nullptr, nullptr, nullptr));
    if (dataset == nullptr) {
        return OperationResult::Fail("Cannot open sample vector file: " + file_path);
    }

    OGRLayer* layer = dataset->GetLayer(0);
    if (layer == nullptr) {
        GDALClose(dataset);
        return OperationResult::Fail("Sample vector file has no readable layer: " + file_path);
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
            return OperationResult::Fail("Sample layer has no source projection for coordinate transformation");
        }
        if (target_spatial_reference.SetFromUserInput(target_projection_wkt.toUtf8().constData()) != OGRERR_NONE) {
            GDALClose(dataset);
            return OperationResult::Fail("Target projection is invalid");
        }
        target_spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        if (!source_spatial_reference->IsSame(&target_spatial_reference)) {
            transformation.reset(OGRCreateCoordinateTransformation(
                source_spatial_reference.get(), &target_spatial_reference));
            if (transformation == nullptr) {
                GDALClose(dataset);
                return OperationResult::Fail("Cannot create sample coordinate transformation");
            }
        }
    }

    QVector<Sample> next_samples;
    layer->ResetReading();
    OGRFeature* feature = nullptr;
    int feature_number = 0;
    while ((feature = layer->GetNextFeature()) != nullptr) {
        ++feature_number;
        const OGRGeometry* geometry = feature->GetGeometryRef();
        if (geometry == nullptr || geometry->IsEmpty()
            || wkbFlatten(geometry->getGeometryType()) != wkbPoint) {
            OGRFeature::DestroyFeature(feature);
            GDALClose(dataset);
            return OperationResult::Fail("Sample layer contains an invalid point geometry");
        }

        OGRPoint point = *static_cast<const OGRPoint*>(geometry);
        if (transformation != nullptr && point.transform(transformation.get()) != OGRERR_NONE) {
            OGRFeature::DestroyFeature(feature);
            GDALClose(dataset);
            return OperationResult::Fail("Cannot transform sample point to target projection");
        }

        Sample sample;
        sample.x = point.getX();
        sample.y = point.getY();

        ReadIntegerField(feature, "sample_id", &sample.sample_id);
        ReadIntegerField(feature, "classified_label", &sample.classified_label);
        ReadIntegerField(feature, "ground_truth_label", &sample.ground_truth_label);
        ReadStringField(feature, "stratum_id", &sample.stratum_id);
        ReadStringField(feature, "cluster_id", &sample.cluster_id);
        ReadStringField(feature, "note", &sample.note);

        QString text;
        if (ReadStringField(feature, "sampling_method", &text)) {
            if (!IsKnownSamplingMethod(text)) {
                const OperationResult result = InvalidEnumResult(
                    feature, feature_number, "sampling_method", text);
                OGRFeature::DestroyFeature(feature);
                GDALClose(dataset);
                return result;
            }
            sample.sampling_method = SamplingMethodFromString(text);
        }
        if (ReadStringField(feature, "review_status", &text)) {
            if (!IsKnownReviewStatus(text)) {
                const OperationResult result = InvalidEnumResult(
                    feature, feature_number, "review_status", text);
                OGRFeature::DestroyFeature(feature);
                GDALClose(dataset);
                return result;
            }
            sample.review_status = ReviewStatusFromString(text);
        }
        if (ReadStringField(feature, "quality_level", &text)) {
            if (!IsKnownQualityLevel(text)) {
                const OperationResult result = InvalidEnumResult(
                    feature, feature_number, "quality_level", text);
                OGRFeature::DestroyFeature(feature);
                GDALClose(dataset);
                return result;
            }
            sample.quality_level = QualityLevelFromString(text);
        }

        next_samples.push_back(sample);
        OGRFeature::DestroyFeature(feature);
    }

    GDALClose(dataset);
    if (next_samples.isEmpty()) {
        return OperationResult::Fail("Sample layer contains no point features");
    }

    *samples = std::move(next_samples);
    return OperationResult::Ok("Samples read successfully");
}

bool VectorReader::Contains(double x, double y) const {
    if (spatial_index_ == nullptr || spatial_index_->tree == nullptr
        || !std::isfinite(x) || !std::isfinite(y)) {
        return false;
    }

    OGRPoint point(x, y);
    const CPLRectObj query{x, y, x, y};
    int candidate_count = 0;
    void** candidates =
        CPLQuadTreeSearch(spatial_index_->tree, &query, &candidate_count);
    bool contains = false;
    for (int index = 0; index < candidate_count; ++index) {
        const SpatialIndex::Entry* entry =
            static_cast<const SpatialIndex::Entry*>(candidates[index]);
        ++exact_geometry_checks_;
        if (GeometryContainsOrTouches(entry->geometry, &point)) {
            contains = true;
            break;
        }
    }
    CPLFree(candidates);
    return contains;
}

OperationResult VectorReader::BuildPixelMask(
    const RasterInfo& raster_info,
    PixelMask* mask) const {
    if (mask == nullptr) {
        return OperationResult::Fail("Pixel mask output is null");
    }
    if (!IsOpen()) {
        return OperationResult::Fail("Study area is not open");
    }
    if (!raster_info.has_geo_transform
        || raster_info.width <= 0 || raster_info.height <= 0) {
        return OperationResult::Fail("Raster grid is invalid");
    }

    EnsureGdalInitialized();

    double inverse_geo_transform[6];
    if (!GDALInvGeoTransform(
            raster_info.geo_transform.data(), inverse_geo_transform)) {
        return OperationResult::Fail("Raster geotransform is not invertible");
    }

    const auto to_pixel = [&inverse_geo_transform](
                              double x, double y,
                              double* column, double* row) {
        *column = inverse_geo_transform[0]
                  + x * inverse_geo_transform[1]
                  + y * inverse_geo_transform[2];
        *row = inverse_geo_transform[3]
               + x * inverse_geo_transform[4]
               + y * inverse_geo_transform[5];
    };

    const VectorExtent& extent = info_.extent;
    const double xs[2] = {extent.min_x, extent.max_x};
    const double ys[2] = {extent.min_y, extent.max_y};
    double min_column = std::numeric_limits<double>::infinity();
    double max_column = -std::numeric_limits<double>::infinity();
    double min_row = std::numeric_limits<double>::infinity();
    double max_row = -std::numeric_limits<double>::infinity();
    for (double x : xs) {
        for (double y : ys) {
            double column = 0.0;
            double row = 0.0;
            to_pixel(x, y, &column, &row);
            if (!std::isfinite(column) || !std::isfinite(row)) {
                return OperationResult::Fail("Study-area bounds do not map to finite pixel coordinates");
            }
            min_column = std::min(min_column, column);
            max_column = std::max(max_column, column);
            min_row = std::min(min_row, row);
            max_row = std::max(max_row, row);
        }
    }

    const double clipped_min_column = std::max(0.0, std::floor(min_column));
    const double clipped_max_column = std::min(double(raster_info.width - 1), std::ceil(max_column));
    const double clipped_min_row = std::max(0.0, std::floor(min_row));
    const double clipped_max_row = std::min(double(raster_info.height - 1), std::ceil(max_row));
    if (clipped_min_column > clipped_max_column || clipped_min_row > clipped_max_row) {
        *mask = PixelMask();
        return OperationResult::Ok("Study area is outside the raster");
    }

    const int column_min = static_cast<int>(clipped_min_column);
    const int column_max = static_cast<int>(clipped_max_column);
    const int row_min = static_cast<int>(clipped_min_row);
    const int row_max = static_cast<int>(clipped_max_row);
    const int mask_width = column_max - column_min + 1;
    const int mask_height = row_max - row_min + 1;
    const std::array<double, 6>& raster_gt = raster_info.geo_transform;
    double mask_geo_transform[6] = {
        raster_gt[0] + column_min * raster_gt[1]
            + row_min * raster_gt[2],
        raster_gt[1],
        raster_gt[2],
        raster_gt[3] + column_min * raster_gt[4]
            + row_min * raster_gt[5],
        raster_gt[4],
        raster_gt[5],
    };

    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("MEM");
    if (driver == nullptr) {
        return OperationResult::Fail("MEM driver is unavailable");
    }
    GDALDataset* dataset = driver->Create(
        "", mask_width, mask_height, 1, GDT_Byte, nullptr);
    if (dataset == nullptr) {
        return OperationResult::Fail("Cannot create in-memory mask dataset");
    }
    dataset->SetGeoTransform(mask_geo_transform);
    if (!raster_info.projection_wkt.isEmpty()) {
        dataset->SetProjection(
            raster_info.projection_wkt.toUtf8().constData());
    }

    std::vector<OGRGeometryH> geometry_handles;
    geometry_handles.reserve(geometries_.size());
    for (OGRGeometry* geometry : geometries_) {
        geometry_handles.push_back(static_cast<OGRGeometryH>(geometry));
    }
    std::vector<double> burn_values(geometry_handles.size(), 1.0);
    int band_index = 1;
    const CPLErr rasterize_result = GDALRasterizeGeometries(
        static_cast<GDALDatasetH>(dataset),
        1,
        &band_index,
        static_cast<int>(geometry_handles.size()),
        geometry_handles.data(),
        nullptr,
        nullptr,
        burn_values.data(),
        nullptr,
        nullptr,
        nullptr);
    if (rasterize_result != CE_None) {
        GDALClose(dataset);
        return OperationResult::Fail("Cannot rasterize study area mask");
    }

    PixelMask next_mask;
    next_mask.column_offset = column_min;
    next_mask.row_offset = row_min;
    next_mask.width = mask_width;
    next_mask.height = mask_height;
    next_mask.data.assign(
        static_cast<std::size_t>(mask_width) * mask_height, 0);
    GDALRasterBand* band = dataset->GetRasterBand(1);
    if (band == nullptr) {
        GDALClose(dataset);
        return OperationResult::Fail("Cannot access mask band");
    }
    const CPLErr read_result = band->RasterIO(
        GF_Read, 0, 0, mask_width, mask_height, next_mask.data.data(),
        mask_width, mask_height, GDT_Byte, 0, 0, nullptr);
    GDALClose(dataset);
    if (read_result != CE_None) {
        return OperationResult::Fail("Cannot read study area mask");
    }

    *mask = std::move(next_mask);
    return OperationResult::Ok("Study area mask built successfully");
}

bool VectorReader::Intersects(const OGRGeometry* geometry) const {
    if (spatial_index_ == nullptr || spatial_index_->tree == nullptr
        || geometry == nullptr || geometry->IsEmpty()) {
        return false;
    }

    OGREnvelope envelope;
    geometry->getEnvelope(&envelope);
    const CPLRectObj query{
        envelope.MinX, envelope.MinY, envelope.MaxX, envelope.MaxY};
    int candidate_count = 0;
    void** candidates =
        CPLQuadTreeSearch(spatial_index_->tree, &query, &candidate_count);
    bool intersects = false;
    for (int index = 0; index < candidate_count; ++index) {
        const SpatialIndex::Entry* entry =
            static_cast<const SpatialIndex::Entry*>(candidates[index]);
        ++exact_geometry_checks_;
        if (GeometriesHavePositiveAreaOverlap(entry->geometry, geometry)) {
            intersects = true;
            break;
        }
    }
    CPLFree(candidates);
    return intersects;
}

void VectorReader::ResetExactGeometryChecks() const {
    exact_geometry_checks_ = 0;
}

qint64 VectorReader::ExactGeometryChecks() const {
    return exact_geometry_checks_;
}

void VectorReader::Close() {
    spatial_index_.reset();
    DestroyGeometries(&geometries_);
    exact_geometry_checks_ = 0;
    info_ = RoiInfo();
    display_data_ =
        StudyAreaDisplayData();
}

bool VectorReader::IsOpen() const {
    return !geometries_.empty();
}

const RoiInfo& VectorReader::info() const {
    return info_;
}

const StudyAreaDisplayData&
VectorReader::display_data() const {
    return display_data_;
}

}  // namespace sampling
