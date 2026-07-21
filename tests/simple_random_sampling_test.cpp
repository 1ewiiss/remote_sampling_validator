#include "../src/core/data_service.h"
#include "../src/core/simple_random_sampling.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>

#include <cpl_conv.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QByteArray>
#include <QDir>
#include <QString>
#include <QVector>

namespace {

bool ExpectTrue(bool condition, const char* message) {
    if (condition) {
        return true;
    }
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

QString TestDirectoryPath() {
    const auto path = std::filesystem::temp_directory_path()
                      / "remote_sampling_validator_simple_random_test";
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

bool CreateRaster(const QString& file_path) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    GDALDataset* dataset = driver == nullptr
                               ? nullptr
                               : driver->Create(file_path.toUtf8().constData(), 10, 10, 1, GDT_Int16, nullptr);
    if (dataset == nullptr) {
        return false;
    }
    double transform[6] = {0.0, 1.0, 0.0, 10.0, 0.0, -1.0};
    dataset->SetGeoTransform(transform);
    OGRSpatialReference spatial_reference;
    spatial_reference.importFromEPSG(3857);
    spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    char* wkt = nullptr;
    spatial_reference.exportToWkt(&wkt);
    dataset->SetProjection(wkt);
    CPLFree(wkt);

    std::array<std::int16_t, 100> values = {};
    for (int index = 0; index < static_cast<int>(values.size()); ++index) {
        values[index] = static_cast<std::int16_t>(index + 1);
    }
    values[72] = -9999;
    GDALRasterBand* band = dataset->GetRasterBand(1);
    band->SetNoDataValue(-9999.0);
    const CPLErr result = band->RasterIO(
        GF_Write, 0, 0, 10, 10, values.data(), 10, 10, GDT_Int16, 0, 0, nullptr);
    GDALClose(dataset);
    return result == CE_None;
}

bool CreateRoi(
    const QString& file_path,
    double min_x,
    double min_y,
    double max_x,
    double max_y) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("ESRI Shapefile");
    GDALDataset* dataset = driver == nullptr
                               ? nullptr
                               : driver->Create(file_path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (dataset == nullptr) {
        return false;
    }
    OGRSpatialReference spatial_reference;
    spatial_reference.importFromEPSG(3857);
    spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRLayer* layer = dataset->CreateLayer("roi", &spatial_reference, wkbPolygon, nullptr);
    if (layer == nullptr) {
        GDALClose(dataset);
        return false;
    }
    OGRLinearRing ring;
    ring.addPoint(min_x, min_y);
    ring.addPoint(max_x, min_y);
    ring.addPoint(max_x, max_y);
    ring.addPoint(min_x, max_y);
    ring.addPoint(min_x, min_y);
    OGRPolygon polygon;
    polygon.addRing(&ring);
    OGRFeature* feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
    feature->SetGeometry(&polygon);
    const OGRErr result = layer->CreateFeature(feature);
    OGRFeature::DestroyFeature(feature);
    GDALClose(dataset);
    return result == OGRERR_NONE;
}

bool SamplesEqual(const QVector<sampling::Sample>& left, const QVector<sampling::Sample>& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (int index = 0; index < left.size(); ++index) {
        const sampling::Sample& a = left[index];
        const sampling::Sample& b = right[index];
        if (a.sample_id != b.sample_id || a.x != b.x || a.y != b.y
            || a.classified_label != b.classified_label
            || a.sampling_method != b.sampling_method) {
            return false;
        }
    }
    return true;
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
    const QString raster_path = directory + "/classification.tif";
    const QString roi_path = directory + "/roi.shp";
    const QString outside_roi_path = directory + "/outside.shp";
    const QString no_data_roi_path = directory + "/no_data.shp";
    if (!CreateRaster(raster_path)
        || !CreateRoi(roi_path, 2.0, 2.0, 8.0, 8.0)
        || !CreateRoi(no_data_roi_path, 2.0, 2.0, 3.0, 3.0)
        || !CreateRoi(outside_roi_path, 20.0, 20.0, 30.0, 30.0)) {
        QDir(directory).removeRecursively();
        return 1;
    }

    sampling::RasterReader raster_reader;
    sampling::VectorReader roi_reader;
    bool ok = ExpectTrue(raster_reader.Open(raster_path).ok, "test raster should open");
    ok = ExpectTrue(roi_reader.OpenRoi(roi_path, raster_reader.info().projection_wkt).ok,
                    "test ROI should open") && ok;

    sampling::SimpleRandomSamplingParameters parameters;
    parameters.sample_count = 25;
    parameters.random_seed = 20260720;
    parameters.maximum_attempts = 10000;
    sampling::SimpleRandomSampling algorithm(&raster_reader, &roi_reader, parameters);
    QVector<sampling::Sample> first_samples;
    sampling::OperationResult result = algorithm.Generate(&first_samples);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(first_samples.size() == 25, "simple random sampling should return requested count") && ok;
    for (int index = 0; index < first_samples.size(); ++index) {
        const sampling::Sample& sample = first_samples[index];
        int expected_label = -1;
        ok = ExpectTrue(roi_reader.Contains(sample.x, sample.y), "every random sample should be inside ROI") && ok;
        ok = ExpectTrue(raster_reader.GetValue(sample.x, sample.y, &expected_label).ok
                            && sample.classified_label == expected_label
                            && sample.classified_label != -9999,
                        "every random sample should carry its raster label") && ok;
        ok = ExpectTrue(sample.sample_id == index + 1
                            && sample.sampling_method == sampling::SamplingMethod::kSimpleRandom
                            && sample.ground_truth_label == -1
                            && sample.review_status == sampling::ReviewStatus::kPending
                            && sample.quality_level == sampling::QualityLevel::kC,
                        "random sample defaults should be initialized") && ok;
    }

    sampling::SimpleRandomSampling repeated_algorithm(&raster_reader, &roi_reader, parameters);
    QVector<sampling::Sample> repeated_samples;
    result = repeated_algorithm.Generate(&repeated_samples);
    ok = ExpectTrue(result.ok && SamplesEqual(first_samples, repeated_samples),
                    "same seed should reproduce random samples exactly") && ok;

    QVector<sampling::Sample> preserved_samples(1);
    preserved_samples[0].sample_id = 999;
    parameters.sample_count = 0;
    sampling::SimpleRandomSampling invalid_algorithm(&raster_reader, &roi_reader, parameters);
    result = invalid_algorithm.Generate(&preserved_samples);
    ok = ExpectTrue(!result.ok && preserved_samples.size() == 1
                        && preserved_samples[0].sample_id == 999,
                    "invalid count should fail transactionally") && ok;
    ok = ExpectTrue(!invalid_algorithm.Generate(nullptr).ok, "null output should be rejected") && ok;

    sampling::VectorReader outside_reader;
    ok = ExpectTrue(outside_reader.OpenRoi(outside_roi_path, raster_reader.info().projection_wkt).ok,
                    "outside ROI should open") && ok;
    parameters.sample_count = 1;
    parameters.maximum_attempts = 20;
    sampling::SimpleRandomSampling exhausted_algorithm(&raster_reader, &outside_reader, parameters);
    result = exhausted_algorithm.Generate(&preserved_samples);
    ok = ExpectTrue(!result.ok && preserved_samples[0].sample_id == 999,
                    "attempt exhaustion should preserve output") && ok;

    sampling::VectorReader no_data_reader;
    ok = ExpectTrue(no_data_reader.OpenRoi(
                        no_data_roi_path, raster_reader.info().projection_wkt).ok,
                    "NoData-only ROI should open") && ok;
    parameters.maximum_attempts = 20;
    sampling::SimpleRandomSampling no_data_algorithm(
        &raster_reader, &no_data_reader, parameters);
    result = no_data_algorithm.Generate(&preserved_samples);
    ok = ExpectTrue(!result.ok && preserved_samples[0].sample_id == 999,
                    "NoData-only ROI should exhaust without emitting invalid samples") && ok;

    sampling::DataService service;
    sampling::RasterDisplayData raster_display;
    sampling::StudyAreaDisplayData roi_display;
    ok = ExpectTrue(service.LoadRaster(raster_path, &raster_display).ok
                        && service.LoadStudyArea(roi_path, &roi_display).ok,
                    "service should load sampling inputs") && ok;
    parameters.sample_count = 12;
    parameters.maximum_attempts = 10000;
    QVector<sampling::Sample> service_samples;
    result = service.GenerateSimpleRandomSamples(parameters, &service_samples);
    ok = ExpectTrue(result.ok && service_samples.size() == 12
                        && service.project().samples.size() == 12
                        && service.project().sampling_method == sampling::SamplingMethod::kSimpleRandom,
                    "service should expose and persist simple random sampling") && ok;

    QDir(directory).removeRecursively();
    return ok ? 0 : 1;
}
