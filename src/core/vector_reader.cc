#include "vector_reader.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include <cpl_conv.h>
#include <gdal_priv.h>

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

VectorReader::~VectorReader() {
    Close();
}

VectorReader::VectorReader(VectorReader&& other) noexcept
    : geometries_(std::move(other.geometries_)),
      info_(std::move(other.info_)),
      display_data_(std::move(other.display_data_)) {
    other.geometries_.clear();
    other.info_ = RoiInfo();
    other.display_data_ = StudyAreaDisplayData();
}

VectorReader& VectorReader::operator=(VectorReader&& other) noexcept {
    if (this != &other) {
        Close();
        geometries_ = std::move(other.geometries_);
        info_ = std::move(other.info_);
        display_data_ = std::move(other.display_data_);
        other.geometries_.clear();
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

    GDALAllRegister();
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

    GDALAllRegister();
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

    geometries_ =
        std::move(next_geometries);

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

    GDALAllRegister();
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
    while ((feature = layer->GetNextFeature()) != nullptr) {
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
            sample.sampling_method = SamplingMethodFromString(text);
        }
        if (ReadStringField(feature, "review_status", &text)) {
            sample.review_status = ReviewStatusFromString(text);
        }
        if (ReadStringField(feature, "quality_level", &text)) {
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
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return false;
    }

    OGRPoint point(x, y);
    for (const OGRGeometry* geometry : geometries_) {
        if (GeometryContainsOrTouches(geometry, &point)) {
            return true;
        }
    }
    return false;
}

void VectorReader::Close() {
    DestroyGeometries(&geometries_);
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
