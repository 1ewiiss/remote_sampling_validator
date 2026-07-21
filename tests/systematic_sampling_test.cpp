#include "../src/core/data_service.h"
#include "../src/core/systematic_sampling.h"

#include <array>
#include <cmath>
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
                      / "remote_sampling_validator_systematic_test";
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
    if (!CreateRaster(raster_path) || !CreateRoi(roi_path, 2.0, 2.0, 8.0, 8.0)) {
        QDir(directory).removeRecursively();
        return 1;
    }

    sampling::RasterReader raster_reader;
    sampling::VectorReader roi_reader;
    bool ok = ExpectTrue(raster_reader.Open(raster_path).ok, "test raster should open");
    ok = ExpectTrue(roi_reader.OpenRoi(roi_path, raster_reader.info().projection_wkt).ok,
                    "test ROI should open") && ok;

    sampling::SystematicSamplingParameters parameters;
    parameters.spacing_x = 2.0;
    parameters.spacing_y = 2.0;
    parameters.offset_x = 0.5;
    parameters.offset_y = 0.5;
    parameters.random_start = false;
    sampling::SystematicSampling algorithm(&raster_reader, &roi_reader, parameters);
    QVector<sampling::Sample> fixed_samples;
    sampling::OperationResult result = algorithm.Generate(&fixed_samples);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(fixed_samples.size() == 8,
                    "fixed grid should exclude its one NoData position") && ok;
    for (int index = 0; index < fixed_samples.size(); ++index) {
        const sampling::Sample& sample = fixed_samples[index];
        int expected_label = -1;
        const double x_remainder = std::fmod(sample.x - 2.5, 2.0);
        const double y_remainder = std::fmod(sample.y - 2.5, 2.0);
        ok = ExpectTrue(std::abs(x_remainder) < 1e-12 && std::abs(y_remainder) < 1e-12,
                        "systematic coordinates should follow configured spacing and offset") && ok;
        ok = ExpectTrue(roi_reader.Contains(sample.x, sample.y)
                            && raster_reader.GetValue(sample.x, sample.y, &expected_label).ok
                            && sample.classified_label == expected_label
                            && sample.classified_label != -9999,
                        "systematic sample should be inside ROI with matching raster label") && ok;
        ok = ExpectTrue(sample.sample_id == index + 1
                            && sample.sampling_method == sampling::SamplingMethod::kSystematic,
                        "systematic sample fields should be initialized") && ok;
    }

    parameters.random_start = true;
    parameters.random_seed = 987654321;
    sampling::SystematicSampling first_random(&raster_reader, &roi_reader, parameters);
    sampling::SystematicSampling second_random(&raster_reader, &roi_reader, parameters);
    QVector<sampling::Sample> first_random_samples;
    QVector<sampling::Sample> second_random_samples;
    result = first_random.Generate(&first_random_samples);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    result = second_random.Generate(&second_random_samples);
    ok = ExpectTrue(result.ok && SamplesEqual(first_random_samples, second_random_samples),
                    "same seed should reproduce systematic random start") && ok;

    QVector<sampling::Sample> preserved_samples(1);
    preserved_samples[0].sample_id = 999;
    parameters.random_start = false;
    parameters.spacing_x = 0.0;
    sampling::SystematicSampling invalid_spacing(&raster_reader, &roi_reader, parameters);
    result = invalid_spacing.Generate(&preserved_samples);
    ok = ExpectTrue(!result.ok && preserved_samples[0].sample_id == 999,
                    "zero spacing should fail transactionally") && ok;

    parameters.spacing_x = 2.0;
    parameters.offset_x = 2.0;
    sampling::SystematicSampling invalid_offset(&raster_reader, &roi_reader, parameters);
    result = invalid_offset.Generate(&preserved_samples);
    ok = ExpectTrue(!result.ok && preserved_samples[0].sample_id == 999,
                    "offset outside spacing should be rejected") && ok;
    ok = ExpectTrue(!invalid_offset.Generate(nullptr).ok, "null output should be rejected") && ok;

    parameters.spacing_x = 0.001;
    parameters.spacing_y = 0.001;
    parameters.offset_x = 0.0;
    parameters.offset_y = 0.0;
    sampling::SystematicSampling oversized_grid(&raster_reader, &roi_reader, parameters);
    result = oversized_grid.Generate(&preserved_samples);
    ok = ExpectTrue(!result.ok && preserved_samples[0].sample_id == 999,
                    "oversized systematic grid should be rejected before generation") && ok;

    sampling::DataService service;
    sampling::RasterDisplayData raster_display;
    sampling::StudyAreaDisplayData roi_display;
    ok = ExpectTrue(service.LoadRaster(raster_path, &raster_display).ok
                        && service.LoadStudyArea(roi_path, &roi_display).ok,
                    "service should load systematic sampling inputs") && ok;
    parameters.spacing_x = 2.0;
    parameters.spacing_y = 2.0;
    parameters.offset_x = 0.5;
    parameters.offset_y = 0.5;
    QVector<sampling::Sample> service_samples;
    result = service.GenerateSystematicSamples(parameters, &service_samples);
    ok = ExpectTrue(result.ok && service_samples.size() == 8
                        && service.project().samples.size() == 8
                        && service.project().sampling_method == sampling::SamplingMethod::kSystematic,
                    "service should expose and persist systematic sampling") && ok;

    QDir(directory).removeRecursively();
    return ok ? 0 : 1;
}
