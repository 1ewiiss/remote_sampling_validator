#include "../src/core/strata_layer.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>

#include <cpl_conv.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QByteArray>
#include <QDir>
#include <QString>

namespace {

bool ExpectTrue(bool condition, const char* message) {
    if (condition) {
        return true;
    }
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

bool ExpectEqual(const QString& actual, const QString& expected, const char* message) {
    if (actual == expected) {
        return true;
    }
    std::cerr << "FAIL: " << message << ", expected " << expected.toStdString()
              << ", actual " << actual.toStdString() << '\n';
    return false;
}

QString TestDirectoryPath() {
    const auto path = std::filesystem::temp_directory_path()
                      / "remote_sampling_validator_strata_layer_test";
    return QString::fromStdWString(path.wstring());
}

void ConfigureProjData() {
    const QByteArray local_app_data = qgetenv("LOCALAPPDATA");
    if (local_app_data.isEmpty()) {
        return;
    }
    const QString path = QString::fromLocal8Bit(local_app_data)
                         + "/vcpkg/remote_sampling_validator/x64-windows-v142/share/proj";
    if (QDir(path).exists()) {
        CPLSetConfigOption("PROJ_DATA", path.toUtf8().constData());
    }
}

QString ProjectionWkt(int epsg) {
    OGRSpatialReference spatial_reference;
    if (spatial_reference.importFromEPSG(epsg) != OGRERR_NONE) {
        return QString();
    }
    spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    char* wkt = nullptr;
    if (spatial_reference.exportToWkt(&wkt) != OGRERR_NONE) {
        return QString();
    }
    const QString result = QString::fromUtf8(wkt);
    CPLFree(wkt);
    return result;
}

OGRPolygon CreateRectangle(double min_x, double min_y, double max_x, double max_y) {
    OGRLinearRing ring;
    ring.addPoint(min_x, min_y);
    ring.addPoint(max_x, min_y);
    ring.addPoint(max_x, max_y);
    ring.addPoint(min_x, max_y);
    ring.addPoint(min_x, min_y);
    OGRPolygon polygon;
    polygon.addRing(&ring);
    return polygon;
}

bool AddFeature(OGRLayer* layer, const QString& stratum_id, const OGRGeometry* geometry) {
    OGRFeature* feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
    feature->SetField("stratum", stratum_id.toUtf8().constData());
    feature->SetGeometry(geometry);
    const OGRErr result = layer->CreateFeature(feature);
    OGRFeature::DestroyFeature(feature);
    return result == OGRERR_NONE;
}

bool CreateStrataDataset(const QString& file_path, bool has_projection) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("ESRI Shapefile");
    if (driver == nullptr) {
        std::cerr << "FAIL: ESRI Shapefile driver is unavailable\n";
        return false;
    }
    GDALDataset* dataset = driver == nullptr
                               ? nullptr
                               : driver->Create(file_path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (dataset == nullptr) {
        std::cerr << "FAIL: cannot create strata dataset: " << file_path.toStdString() << '\n';
        return false;
    }

    OGRSpatialReference spatial_reference;
    spatial_reference.importFromEPSG(4326);
    spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRLayer* layer = dataset->CreateLayer(
        "strata", has_projection ? &spatial_reference : nullptr, wkbUnknown, nullptr);
    if (layer == nullptr) {
        std::cerr << "FAIL: cannot create strata layer\n";
        GDALClose(dataset);
        return false;
    }
    OGRFieldDefn id_field("stratum", OFTString);
    if (layer->CreateField(&id_field) != OGRERR_NONE) {
        std::cerr << "FAIL: cannot create stratum field\n";
        GDALClose(dataset);
        return false;
    }

    const OGRPolygon first = CreateRectangle(0.0, 0.0, 2.0, 2.0);
    const OGRPolygon overlap = CreateRectangle(1.0, 1.0, 3.0, 3.0);
    const OGRPolygon multi_left = CreateRectangle(4.0, 0.0, 5.0, 1.0);
    const OGRPolygon multi_right = CreateRectangle(6.0, 0.0, 7.0, 1.0);
    OGRMultiPolygon multi_polygon;
    multi_polygon.addGeometry(&multi_left);
    multi_polygon.addGeometry(&multi_right);

    const bool result = AddFeature(layer, "first", &first)
                        && AddFeature(layer, "overlap", &overlap)
                        && AddFeature(layer, "multi", &multi_polygon);
    if (!result) {
        std::cerr << "FAIL: cannot create one or more strata features\n";
    }
    GDALClose(dataset);
    return result;
}

bool TransformPoint(int source_epsg, int target_epsg, double* x, double* y) {
    OGRSpatialReference source;
    OGRSpatialReference target;
    source.importFromEPSG(source_epsg);
    target.importFromEPSG(target_epsg);
    source.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    std::unique_ptr<OGRCoordinateTransformation, void (*)(OGRCoordinateTransformation*)> transformation(
        OGRCreateCoordinateTransformation(&source, &target), OGRCoordinateTransformation::DestroyCT);
    return transformation != nullptr && transformation->Transform(1, x, y) != 0;
}

}  // namespace

int main() {
    ConfigureProjData();
    GDALAllRegister();
    const QString directory = TestDirectoryPath();
    QDir(directory).removeRecursively();
    if (!QDir().mkpath(directory)) {
        return 1;
    }

    const QString valid_path = directory + "/strata.shp";
    const QString no_projection_path = directory + "/strata_no_projection.shp";
    if (!CreateStrataDataset(valid_path, true)
        || !CreateStrataDataset(no_projection_path, false)) {
        QDir(directory).removeRecursively();
        return 1;
    }

    bool ok = true;
    sampling::StrataLayer strata_layer;
    const QString target_projection = ProjectionWkt(3857);
    sampling::OperationResult result = strata_layer.Open(valid_path, "stratum", target_projection);
    ok = ExpectTrue(result.ok && strata_layer.IsOpen(), result.message.toUtf8().constData()) && ok;

    double x = 0.0;
    double y = 0.0;
    ok = ExpectTrue(TransformPoint(4326, 3857, &x, &y), "test coordinate should transform") && ok;
    ok = ExpectEqual(strata_layer.FindStratumId(x, y), "first",
                     "overlap lookup should return the first feature") && ok;

    x = 0.0;
    y = 0.0;
    ok = ExpectTrue(TransformPoint(4326, 3857, &x, &y), "boundary coordinate should transform") && ok;
    ok = ExpectEqual(strata_layer.FindStratumId(x, y), "first",
                     "polygon boundary should be included") && ok;

    x = 6.5;
    y = 0.5;
    ok = ExpectTrue(TransformPoint(4326, 3857, &x, &y), "multipolygon coordinate should transform") && ok;
    ok = ExpectEqual(strata_layer.FindStratumId(x, y), "multi",
                     "multipolygon member should be searchable") && ok;
    ok = ExpectTrue(strata_layer.FindStratumId(std::numeric_limits<double>::quiet_NaN(), 0.0).isEmpty(),
                    "non-finite coordinates should not match") && ok;

    result = strata_layer.Open(valid_path, "missing_field", target_projection);
    ok = ExpectTrue(!result.ok && strata_layer.IsOpen(),
                    "missing ID field should fail while preserving current state") && ok;
    x = 1.0;
    y = 1.0;
    TransformPoint(4326, 3857, &x, &y);
    ok = ExpectEqual(strata_layer.FindStratumId(x, y), "first",
                     "failed open should preserve prior geometries") && ok;

    result = strata_layer.Open(no_projection_path, "stratum", target_projection);
    ok = ExpectTrue(!result.ok && strata_layer.IsOpen(),
                    "missing source projection should reject required transformation transactionally") && ok;
    result = strata_layer.Open(valid_path, "stratum", "not-a-coordinate-system");
    ok = ExpectTrue(!result.ok && strata_layer.IsOpen(),
                    "invalid target projection should be rejected transactionally") && ok;

    strata_layer.Close();
    ok = ExpectTrue(!strata_layer.IsOpen() && strata_layer.FindStratumId(1.0, 1.0).isEmpty(),
                    "closed layer should contain no strata") && ok;
    QDir(directory).removeRecursively();
    return ok ? 0 : 1;
}
