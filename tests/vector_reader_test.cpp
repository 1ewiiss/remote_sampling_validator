#include "../src/core/vector_reader.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <utility>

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

bool ExpectEqual(int actual, int expected, const char* message) {
    if (actual == expected) {
        return true;
    }

    std::cerr << "FAIL: " << message << ", expected " << expected << ", actual " << actual << '\n';
    return false;
}

bool ExpectEqual(const QString& actual, const QString& expected, const char* message) {
    if (actual == expected) {
        return true;
    }

    std::cerr << "FAIL: " << message << ", expected " << expected.toStdString() << ", actual "
              << actual.toStdString() << '\n';
    return false;
}

bool ExpectNear(double actual, double expected, const char* message) {
    if (std::abs(actual - expected) < 1e-6) {
        return true;
    }

    std::cerr << "FAIL: " << message << ", expected " << expected << ", actual " << actual << '\n';
    return false;
}

QString TestDirectoryPath() {
    const auto path = std::filesystem::temp_directory_path() / "remote_sampling_validator_vector_reader_test";
    return QString::fromStdWString(path.wstring());
}

void ConfigureProjData() {
    const QByteArray local_app_data = qgetenv("LOCALAPPDATA");
    if (local_app_data.isEmpty()) {
        return;
    }

    const QString proj_data_path = QString::fromLocal8Bit(local_app_data)
                                   + "/vcpkg/remote_sampling_validator/x64-windows-v142/share/proj";
    if (QDir(proj_data_path).exists()) {
        CPLSetConfigOption("PROJ_DATA", proj_data_path.toUtf8().constData());
    }
}

QString ProjectionWktFromEpsg(int epsg) {
    OGRSpatialReference spatial_reference;
    if (spatial_reference.importFromEPSG(epsg) != OGRERR_NONE) {
        return QString();
    }
    spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);

    char* projection_wkt = nullptr;
    if (spatial_reference.exportToWkt(&projection_wkt) != OGRERR_NONE) {
        return QString();
    }

    const QString result = QString::fromUtf8(projection_wkt);
    CPLFree(projection_wkt);
    return result;
}

bool ProjectionMatchesEpsg(const QString& projection_wkt, int epsg) {
    OGRSpatialReference actual;
    OGRSpatialReference expected;
    if (actual.SetFromUserInput(projection_wkt.toUtf8().constData()) != OGRERR_NONE
        || expected.importFromEPSG(epsg) != OGRERR_NONE) {
        return false;
    }
    actual.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    expected.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    return actual.IsSame(&expected);
}

bool CreatePolygonDataset(const char* driver_name, const QString& file_path, bool has_projection = true) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName(driver_name);
    if (driver == nullptr) {
        std::cerr << "FAIL: vector driver is unavailable: " << driver_name << '\n';
        return false;
    }

    GDALDataset* dataset = driver->Create(file_path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (dataset == nullptr) {
        std::cerr << "FAIL: could not create polygon dataset\n";
        return false;
    }

    OGRSpatialReference spatial_reference;
    if (spatial_reference.importFromEPSG(4326) != OGRERR_NONE) {
        GDALClose(dataset);
        return false;
    }
    spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);

    OGRLayer* layer = dataset->CreateLayer(
        "roi", has_projection ? &spatial_reference : nullptr, wkbPolygon, nullptr);
    if (layer == nullptr) {
        GDALClose(dataset);
        return false;
    }

    OGRLinearRing ring;
    ring.addPoint(0.0, 0.0);
    ring.addPoint(10.0, 0.0);
    ring.addPoint(10.0, 4.0);
    ring.addPoint(4.0, 4.0);
    ring.addPoint(4.0, 10.0);
    ring.addPoint(0.0, 10.0);
    ring.addPoint(0.0, 0.0);

    OGRPolygon polygon;
    polygon.addRing(&ring);

    OGRFeature* feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
    feature->SetGeometry(&polygon);
    const OGRErr create_result = layer->CreateFeature(feature);
    OGRFeature::DestroyFeature(feature);
    GDALClose(dataset);
    return create_result == OGRERR_NONE;
}

bool CreatePointDataset(const QString& file_path) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GeoJSON");
    if (driver == nullptr) {
        return false;
    }

    GDALDataset* dataset = driver->Create(file_path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (dataset == nullptr) {
        return false;
    }

    OGRSpatialReference spatial_reference;
    spatial_reference.importFromEPSG(4326);
    spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRLayer* layer = dataset->CreateLayer("samples", &spatial_reference, wkbPoint, nullptr);
    if (layer == nullptr) {
        GDALClose(dataset);
        return false;
    }

    const std::pair<const char*, OGRFieldType> fields[] = {
        {"sample_id", OFTInteger},
        {"sampling_method", OFTString},
        {"classified_label", OFTInteger},
        {"ground_truth_label", OFTInteger},
        {"stratum_id", OFTString},
        {"cluster_id", OFTString},
        {"review_status", OFTString},
        {"quality_level", OFTString},
        {"note", OFTString},
    };
    for (const auto& field : fields) {
        OGRFieldDefn field_definition(field.first, field.second);
        if (layer->CreateField(&field_definition) != OGRERR_NONE) {
            GDALClose(dataset);
            return false;
        }
    }

    OGRFeature* first_feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
    first_feature->SetField("sample_id", 101);
    first_feature->SetField("sampling_method", "stratified");
    first_feature->SetField("classified_label", 4);
    first_feature->SetField("ground_truth_label", 5);
    first_feature->SetField("stratum_id", "forest");
    first_feature->SetField("cluster_id", "cluster-1");
    first_feature->SetField("review_status", "Accepted");
    first_feature->SetField("quality_level", "A");
    first_feature->SetField("note", "verified");
    OGRPoint first_point(1.0, 2.0);
    first_feature->SetGeometry(&first_point);
    const OGRErr first_result = layer->CreateFeature(first_feature);
    OGRFeature::DestroyFeature(first_feature);

    OGRFeature* second_feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
    second_feature->SetField("sample_id", 102);
    OGRPoint second_point(3.0, 4.0);
    second_feature->SetGeometry(&second_point);
    const OGRErr second_result = layer->CreateFeature(second_feature);
    OGRFeature::DestroyFeature(second_feature);

    GDALClose(dataset);
    return first_result == OGRERR_NONE && second_result == OGRERR_NONE;
}

}  // namespace

int main() {
    ConfigureProjData();
    GDALAllRegister();

    const QString test_directory = TestDirectoryPath();
    QDir(test_directory).removeRecursively();
    if (!QDir().mkpath(test_directory)) {
        std::cerr << "FAIL: could not create vector test directory\n";
        return 1;
    }

    const QString geojson_path = test_directory + "/roi.geojson";
    const QString shapefile_path = test_directory + "/roi.shp";
    const QString unprojected_shapefile_path = test_directory + "/roi_without_crs.shp";
    const QString sample_path = test_directory + "/samples.geojson";
    if (!CreatePolygonDataset("GeoJSON", geojson_path)
        || !CreatePolygonDataset("ESRI Shapefile", shapefile_path)
        || !CreatePolygonDataset("ESRI Shapefile", unprojected_shapefile_path, false)
        || !CreatePointDataset(sample_path)) {
        QDir(test_directory).removeRecursively();
        return 1;
    }

    sampling::VectorReader reader;
    sampling::OperationResult result = reader.OpenRoi(geojson_path);
    bool ok = ExpectTrue(result.ok, result.message.toUtf8().constData());
    ok = ExpectTrue(reader.IsOpen(), "GeoJSON ROI should be open") && ok;
    ok = ExpectEqual(reader.info().feature_count, 1, "GeoJSON polygon count should be retained") && ok;
    ok = ExpectTrue(!reader.info().layer_name.isEmpty(), "ROI layer name should be retained") && ok;
    ok = ExpectTrue(!reader.info().projection_wkt.isEmpty(), "ROI projection should be retained") && ok;
    ok = ExpectNear(reader.info().extent.min_x, 0.0, "ROI minimum x should match polygon") && ok;
    ok = ExpectNear(reader.info().extent.min_y, 0.0, "ROI minimum y should match polygon") && ok;
    ok = ExpectNear(reader.info().extent.max_x, 10.0, "ROI maximum x should match polygon") && ok;
    ok = ExpectNear(reader.info().extent.max_y, 10.0, "ROI maximum y should match polygon") && ok;

    const sampling::StudyAreaDisplayData&
        display_data =
        reader.display_data();

    ok = ExpectTrue(
        !display_data.polygons.isEmpty(),
        "ROI display polygons should not be empty") &&
        ok;

    ok = ExpectTrue(
        !display_data
        .polygons
        .first()
        .exterior_ring
        .points
        .isEmpty(),
        "ROI exterior ring should not be empty") &&
        ok;

    ok = ExpectTrue(
        display_data.extent.min_x <
        display_data.extent.max_x &&
        display_data.extent.min_y <
        display_data.extent.max_y,
        "ROI display extent should be valid") &&
        ok;

    ok = ExpectTrue(
        !display_data.coordinate_system.isEmpty(),
        "ROI display coordinate system should not be empty") &&
        ok;

    reader.Close();
    result = reader.OpenRoi(shapefile_path);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectEqual(reader.info().feature_count, 1, "Shapefile polygon count should be retained") && ok;
    ok = ExpectTrue(reader.Contains(2.0, 8.0), "point inside ROI should be accepted") && ok;
    ok = ExpectTrue(!reader.Contains(7.0, 7.0), "point inside extent but outside concave ROI should be rejected") && ok;
    ok = ExpectTrue(reader.Contains(4.0, 7.0), "point on ROI boundary should be accepted") && ok;

    const QString web_mercator_wkt = ProjectionWktFromEpsg(3857);
    result = reader.OpenRoi(geojson_path, web_mercator_wkt);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(ProjectionMatchesEpsg(reader.info().projection_wkt, 3857),
                    "transformed ROI should report target projection") && ok;
    ok = ExpectTrue(reader.Contains(222638.9815865471, 893463.751012646),
                    "transformed point inside ROI should be accepted") && ok;
    ok = ExpectTrue(!reader.Contains(779236.435552915, 781182.2141882492),
                    "transformed point outside concave ROI should be rejected") && ok;

    QVector<sampling::Sample> samples;
    result = reader.ReadSamples(sample_path, &samples);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectEqual(samples.size(), 2, "all point features should become samples") && ok;
    if (samples.size() == 2) {
        const sampling::Sample& first_sample = samples[0];
        ok = ExpectEqual(first_sample.sample_id, 101, "sample id should be read") && ok;
        ok = ExpectNear(first_sample.x, 1.0, "sample x should come from point geometry") && ok;
        ok = ExpectNear(first_sample.y, 2.0, "sample y should come from point geometry") && ok;
        ok = ExpectTrue(first_sample.sampling_method == sampling::SamplingMethod::kStratified,
                        "sampling method should be converted") && ok;
        ok = ExpectEqual(first_sample.classified_label, 4, "classified label should be read") && ok;
        ok = ExpectEqual(first_sample.ground_truth_label, 5, "ground truth label should be read") && ok;
        ok = ExpectEqual(first_sample.stratum_id, QString("forest"), "stratum id should be read") && ok;
        ok = ExpectEqual(first_sample.cluster_id, QString("cluster-1"), "cluster id should be read") && ok;
        ok = ExpectTrue(first_sample.review_status == sampling::ReviewStatus::kAccepted,
                        "review status should be converted") && ok;
        ok = ExpectTrue(first_sample.quality_level == sampling::QualityLevel::kA,
                        "quality level should be converted") && ok;
        ok = ExpectEqual(first_sample.note, QString("verified"), "sample note should be read") && ok;

        const sampling::Sample& second_sample = samples[1];
        ok = ExpectEqual(second_sample.sample_id, 102, "second sample id should be read") && ok;
        ok = ExpectEqual(second_sample.classified_label, -1,
                         "missing classified label should retain default") && ok;
        ok = ExpectTrue(second_sample.review_status == sampling::ReviewStatus::kPending,
                        "missing review status should retain default") && ok;
        ok = ExpectTrue(second_sample.quality_level == sampling::QualityLevel::kC,
                        "missing quality level should retain default") && ok;
    }

    QVector<sampling::Sample> transformed_samples;
    result = reader.ReadSamples(sample_path, &transformed_samples, web_mercator_wkt);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectEqual(transformed_samples.size(), 2, "transformed sample count should be retained") && ok;
    if (transformed_samples.size() == 2) {
        ok = ExpectNear(transformed_samples[0].x, 111319.4907932736,
                        "sample longitude should transform to target x") && ok;
        ok = ExpectNear(transformed_samples[0].y, 222684.2085055441,
                        "sample latitude should transform to target y") && ok;
    }

    const QString missing_path = test_directory + "/missing.geojson";
    result = reader.OpenRoi(missing_path);
    ok = ExpectTrue(!result.ok && !result.message.isEmpty(), "missing ROI should return an error") && ok;
    ok = ExpectTrue(!reader.IsOpen(), "failed ROI open should leave reader closed") && ok;

    result = reader.OpenRoi(sample_path);
    ok = ExpectTrue(!result.ok && !result.message.isEmpty(), "point layer should be rejected as ROI") && ok;
    result = reader.OpenRoi(unprojected_shapefile_path, web_mercator_wkt);
    ok = ExpectTrue(!result.ok && !result.message.isEmpty(),
                    "ROI without source projection should not be transformed") && ok;
    result = reader.OpenRoi(geojson_path, QString("not-a-coordinate-system"));
    ok = ExpectTrue(!result.ok && !result.message.isEmpty(), "invalid target projection should be rejected") && ok;

    QVector<sampling::Sample> preserved_samples(1);
    preserved_samples[0].sample_id = 999;
    result = reader.ReadSamples(missing_path, &preserved_samples);
    ok = ExpectTrue(!result.ok && !result.message.isEmpty(), "missing sample file should return an error") && ok;
    ok = ExpectEqual(preserved_samples.size(), 1, "failed read should preserve existing samples") && ok;
    ok = ExpectEqual(preserved_samples[0].sample_id, 999, "failed read should preserve sample values") && ok;
    result = reader.ReadSamples(geojson_path, &preserved_samples);
    ok = ExpectTrue(!result.ok && !result.message.isEmpty(), "polygon layer should be rejected as samples") && ok;
    result = reader.ReadSamples(sample_path, nullptr);
    ok = ExpectTrue(!result.ok && !result.message.isEmpty(), "null sample output should be rejected") && ok;
    result = reader.ReadSamples(sample_path, &preserved_samples, QString("not-a-coordinate-system"));
    ok = ExpectTrue(!result.ok && !result.message.isEmpty(),
                    "invalid sample target projection should be rejected") && ok;

    reader.Close();
    ok = ExpectTrue(!reader.IsOpen(), "closed ROI reader should report closed state") && ok;
    QDir(test_directory).removeRecursively();
    return ok ? 0 : 1;
}
