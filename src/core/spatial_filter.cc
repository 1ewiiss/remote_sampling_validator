#include "spatial_filter.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include <cpl_conv.h>
#include <cpl_quad_tree.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QFileInfo>

namespace sampling {
namespace {

struct DatasetCloser {
    void operator()(GDALDataset* dataset) const {
        if (dataset != nullptr) {
            GDALClose(dataset);
        }
    }
};

struct GeometryCloser {
    void operator()(OGRGeometry* geometry) const {
        OGRGeometryFactory::destroyGeometry(geometry);
    }
};

using DatasetPtr = std::unique_ptr<GDALDataset, DatasetCloser>;
using GeometryPtr = std::unique_ptr<OGRGeometry, GeometryCloser>;
using TransformPtr = std::unique_ptr<
    OGRCoordinateTransformation,
    decltype(&OGRCoordinateTransformation::DestroyCT)>;

bool IsPolygonal(const OGRGeometry* geometry) {
    if (geometry == nullptr) {
        return false;
    }
    const OGRwkbGeometryType type =
        wkbFlatten(geometry->getGeometryType());
    return type == wkbPolygon || type == wkbMultiPolygon;
}

}  // namespace

struct SpatialFilter::Impl {
    struct Entry {
        GeometryPtr geometry;
        CPLRectObj bounds{};
    };

    ~Impl() {
        if (index != nullptr) {
            CPLQuadTreeDestroy(index);
        }
    }

    static void GetBounds(const void* item, CPLRectObj* bounds) {
        *bounds = static_cast<const Entry*>(item)->bounds;
    }

    std::vector<std::unique_ptr<Entry>> entries;
    CPLQuadTree* index = nullptr;
};

SpatialFilter::SpatialFilter() = default;
SpatialFilter::~SpatialFilter() = default;
SpatialFilter::SpatialFilter(SpatialFilter&& other) noexcept = default;
SpatialFilter& SpatialFilter::operator=(SpatialFilter&& other) noexcept = default;

OperationResult SpatialFilter::Open(
    const QString& vector_path,
    const QString& target_crs,
    SpatialFilter* output) {
    if (output == nullptr) {
        return OperationResult::Fail("Spatial filter output is null");
    }
    if (target_crs.trimmed().isEmpty()) {
        return OperationResult::Fail("Spatial filter target CRS is empty");
    }

    OGRSpatialReference target;
    target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    if (target.SetFromUserInput(target_crs.toUtf8().constData()) != OGRERR_NONE) {
        return OperationResult::Fail("Spatial filter target CRS is invalid");
    }

    const QByteArray path_utf8 =
        QFileInfo(vector_path).absoluteFilePath().toUtf8();
    DatasetPtr dataset(static_cast<GDALDataset*>(GDALOpenEx(
        path_utf8.constData(), GDAL_OF_READONLY | GDAL_OF_VECTOR,
        nullptr, nullptr, nullptr)));
    if (dataset == nullptr || dataset->GetLayerCount() <= 0) {
        return OperationResult::Fail("Cannot open study-area vector dataset");
    }

    std::unique_ptr<Impl> next = std::make_unique<Impl>();
    CPLRectObj global_bounds{};
    bool has_global_bounds = false;
    for (int layer_index = 0;
         layer_index < dataset->GetLayerCount(); ++layer_index) {
        OGRLayer* layer = dataset->GetLayer(layer_index);
        const OGRSpatialReference* source_reference =
            layer == nullptr ? nullptr : layer->GetSpatialRef();
        if (layer == nullptr || source_reference == nullptr) {
            return OperationResult::Fail(
                "Study-area layer is missing a coordinate system");
        }
        std::unique_ptr<OGRSpatialReference> source(source_reference->Clone());
        if (source == nullptr) {
            return OperationResult::Fail("Cannot clone study-area CRS");
        }
        source->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        TransformPtr transformation(
            nullptr, &OGRCoordinateTransformation::DestroyCT);
        if (source->IsSame(&target) == FALSE) {
            transformation.reset(
                OGRCreateCoordinateTransformation(source.get(), &target));
            if (transformation == nullptr) {
                return OperationResult::Fail(
                    "Cannot transform study-area geometry to target CRS");
            }
        }

        layer->ResetReading();
        while (OGRFeature* feature = layer->GetNextFeature()) {
            std::unique_ptr<OGRFeature, decltype(&OGRFeature::DestroyFeature)>
                feature_guard(feature, &OGRFeature::DestroyFeature);
            OGRGeometry* source_geometry = feature->GetGeometryRef();
            if (source_geometry == nullptr || source_geometry->IsEmpty()
                || !IsPolygonal(source_geometry)) {
                return OperationResult::Fail(
                    "Study-area dataset contains a non-polygon geometry");
            }
            GeometryPtr geometry(source_geometry->clone());
            if (transformation != nullptr
                && geometry->transform(transformation.get()) != OGRERR_NONE) {
                return OperationResult::Fail(
                    "Cannot transform study-area geometry to target CRS");
            }
            if (geometry->IsValid() == FALSE) {
                GeometryPtr repaired(geometry->MakeValid());
                if (repaired == nullptr || repaired->IsEmpty()
                    || repaired->IsValid() == FALSE
                    || !IsPolygonal(repaired.get())) {
                    return OperationResult::Fail(
                        "Study-area geometry cannot be repaired");
                }
                geometry = std::move(repaired);
            }

            OGREnvelope envelope;
            geometry->getEnvelope(&envelope);
            if (!std::isfinite(envelope.MinX)
                || !std::isfinite(envelope.MaxX)
                || !std::isfinite(envelope.MinY)
                || !std::isfinite(envelope.MaxY)) {
                return OperationResult::Fail(
                    "Study-area geometry has a non-finite envelope");
            }
            auto entry = std::make_unique<Impl::Entry>();
            entry->geometry = std::move(geometry);
            entry->bounds = {
                envelope.MinX, envelope.MinY, envelope.MaxX, envelope.MaxY};
            if (!has_global_bounds) {
                global_bounds = entry->bounds;
                has_global_bounds = true;
            } else {
                global_bounds.minx = std::min(global_bounds.minx, entry->bounds.minx);
                global_bounds.miny = std::min(global_bounds.miny, entry->bounds.miny);
                global_bounds.maxx = std::max(global_bounds.maxx, entry->bounds.maxx);
                global_bounds.maxy = std::max(global_bounds.maxy, entry->bounds.maxy);
            }
            next->entries.push_back(std::move(entry));
        }
    }
    if (next->entries.empty()) {
        return OperationResult::Fail(
            "Study-area dataset contains no polygon geometry");
    }
    next->index = CPLQuadTreeCreate(&global_bounds, &Impl::GetBounds);
    if (next->index == nullptr) {
        return OperationResult::Fail("Cannot create study-area spatial index");
    }
    CPLQuadTreeSetBucketCapacity(next->index, 8);
    for (const std::unique_ptr<Impl::Entry>& entry : next->entries) {
        CPLQuadTreeInsert(next->index, entry.get());
    }

    SpatialFilter prepared;
    prepared.impl_ = std::move(next);
    *output = std::move(prepared);
    return OperationResult::Ok();
}

bool SpatialFilter::Contains(double x, double y) const {
    if (impl_ == nullptr || impl_->index == nullptr
        || !std::isfinite(x) || !std::isfinite(y)) {
        return false;
    }
    const CPLRectObj query{x, y, x, y};
    int candidate_count = 0;
    void** candidates =
        CPLQuadTreeSearch(impl_->index, &query, &candidate_count);
    OGRPoint point(x, y);
    bool contains = false;
    for (int index = 0; index < candidate_count; ++index) {
        const Impl::Entry* entry =
            static_cast<const Impl::Entry*>(candidates[index]);
        if (entry->geometry->Intersects(&point)) {
            contains = true;
            break;
        }
    }
    CPLFree(candidates);
    return contains;
}

}  // namespace sampling
