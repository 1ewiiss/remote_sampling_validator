#include "../src/core/data_service.h"
#include "../src/core/sample_io.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>

#include <cpl_conv.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QJsonObject>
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
                      / "remote_sampling_validator_data_service_test";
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

bool CreateRaster(const QString& file_path) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (driver == nullptr) {
        return false;
    }
    GDALDataset* dataset = driver->Create(file_path.toUtf8().constData(), 4, 3, 1, GDT_Byte, nullptr);
    if (dataset == nullptr) {
        return false;
    }
    double geo_transform[6] = {0.0, 500000.0, 0.0, 1500000.0, 0.0, -500000.0};
    dataset->SetGeoTransform(geo_transform);
    OGRSpatialReference spatial_reference;
    spatial_reference.importFromEPSG(3857);
    spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    char* projection_wkt = nullptr;
    spatial_reference.exportToWkt(&projection_wkt);
    dataset->SetProjection(projection_wkt);
    CPLFree(projection_wkt);
    std::array<std::uint8_t, 12> values = {1, 2, 3, 4, 2, 3, 4, 5, 3, 4, 5, 6};
    const CPLErr result = dataset->GetRasterBand(1)->RasterIO(
        GF_Write, 0, 0, 4, 3, values.data(), 4, 3, GDT_Byte, 0, 0, nullptr);
    GDALClose(dataset);
    return result == CE_None;
}

bool CreateRoi(const QString& file_path) {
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
    OGRLayer* layer = dataset->CreateLayer("roi", &spatial_reference, wkbPolygon, nullptr);
    if (layer == nullptr) {
        GDALClose(dataset);
        return false;
    }
    OGRFieldDefn stratum_field("stratum", OFTString);
    if (layer->CreateField(&stratum_field) != OGRERR_NONE) {
        GDALClose(dataset);
        return false;
    }
    OGRLinearRing ring;
    ring.addPoint(1.0, 1.0);
    ring.addPoint(8.0, 1.0);
    ring.addPoint(8.0, 8.0);
    ring.addPoint(1.0, 8.0);
    ring.addPoint(1.0, 1.0);
    OGRPolygon polygon;
    polygon.addRing(&ring);
    OGRFeature* feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
    feature->SetField("stratum", "all");
    feature->SetGeometry(&polygon);
    const OGRErr result = layer->CreateFeature(feature);
    OGRFeature::DestroyFeature(feature);
    GDALClose(dataset);
    return result == OGRERR_NONE;
}

sampling::Sample MakeSample() {
    sampling::Sample sample;
    sample.sample_id = 501;
    sample.x = 222638.9815865471;
    sample.y = 334111.1714019596;
    sample.sampling_method = sampling::SamplingMethod::kSimpleRandom;
    sample.classified_label = 3;
    sample.ground_truth_label = 4;
    sample.review_status = sampling::ReviewStatus::kAccepted;
    sample.quality_level = sampling::QualityLevel::kA;
    sample.note = QString::fromUtf8("第一周闭环样本");
    return sample;
}

bool SamplesEqual(
    const QVector<sampling::Sample>& left,
    const QVector<sampling::Sample>& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (int index = 0; index < left.size(); ++index) {
        const sampling::Sample& a = left[index];
        const sampling::Sample& b = right[index];
        if (a.sample_id != b.sample_id || a.x != b.x || a.y != b.y
            || a.sampling_method != b.sampling_method
            || a.classified_label != b.classified_label
            || a.ground_truth_label != b.ground_truth_label
            || a.stratum_id != b.stratum_id || a.cluster_id != b.cluster_id
            || a.review_status != b.review_status || a.quality_level != b.quality_level
            || a.note != b.note) {
            return false;
        }
    }
    return true;
}

bool ProjectsEqual(
    const sampling::ProjectData& left,
    const sampling::ProjectData& right) {
    return left.task_name == right.task_name
           && left.raster_path == right.raster_path
           && left.roi_path == right.roi_path
           && left.sample_path == right.sample_path
           && left.report_path == right.report_path
           && left.sampling_method == right.sampling_method
           && left.sampling_parameters == right.sampling_parameters
           && SamplesEqual(left.samples, right.samples);
}

bool LoadStaleSamplingState(
    sampling::DataService* service,
    const QString& project_path,
    const QString& raster_path,
    const QString& roi_path,
    const QString& sample_path) {
    sampling::ProjectData project;
    project.task_name = "prior task";
    project.raster_path = raster_path;
    project.roi_path = roi_path;
    project.sample_path = sample_path;
    project.report_path = "prior-report.csv";
    project.sampling_method = sampling::SamplingMethod::kSystematic;
    project.sampling_parameters = QJsonObject{{"spacing_x", 500000.0}};
    project.samples = {MakeSample()};
    return sampling::ProjectFile::Save(project, project_path).ok
           && service->LoadProject(project_path).ok;
}

}  // namespace

int main() {
    ConfigureProjData();
    GDALAllRegister();
    const QString test_directory = TestDirectoryPath();
    QDir(test_directory).removeRecursively();
    if (!QDir().mkpath(test_directory)) {
        std::cerr << "FAIL: could not create data service test directory\n";
        return 1;
    }
    const QString raster_path = test_directory + "/classification.tif";
    const QString roi_path = test_directory + "/roi.geojson";
    const QString sample_path = test_directory + "/samples.csv";
    const QString project_path = test_directory + "/task.rsvproj";
    if (!CreateRaster(raster_path) || !CreateRoi(roi_path)
        || !sampling::SampleIo::ExportCsv({MakeSample()}, sample_path).ok) {
        QDir(test_directory).removeRecursively();
        return 1;
    }

    sampling::DataService service;
    sampling::StudyAreaDisplayData study_area_data;
    sampling::OperationResult result = service.LoadStudyArea(roi_path, &study_area_data);
    bool ok = ExpectTrue(!result.ok, "ROI should require a loaded classification raster");

    sampling::RasterDisplayData raster_data;
    result = service.LoadRaster(raster_path, &raster_data);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(service.HasRaster() && !raster_data.preview.isNull(),
                    "raster load should retain reader and display data") && ok;
    ok = ExpectTrue(service.project().raster_path == raster_path,
                    "raster path should enter project state") && ok;

    result = service.LoadStudyArea(roi_path, &study_area_data);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(service.HasStudyArea() && study_area_data.polygons.size() == 1,
                    "ROI load should retain transformed geometry and display data") && ok;
    ok = ExpectTrue(study_area_data.extent.max_x > 800000.0,
                    "ROI should transform from WGS84 to raster coordinates") && ok;

    result = service.ImportSamples(sample_path);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(service.project().samples.size() == 1
                        && service.project().samples[0].sample_id == 501,
                    "sample CSV should enter project state") && ok;

    service.SetProjectSettings(
        "stale sampling state",
        sampling::SamplingMethod::kSimpleRandom,
        QJsonObject{{"sample_count", 1}});
    result = service.LoadStudyArea(roi_path, &study_area_data);
    ok = ExpectTrue(result.ok && service.project().samples.isEmpty()
                        && service.project().sample_path.isEmpty()
                        && service.project().sampling_method == sampling::SamplingMethod::kUnknown
                        && service.project().sampling_parameters.isEmpty(),
                    "replacing ROI should invalidate prior sampling state") && ok;
    result = service.ImportSamples(sample_path);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;

    service.SetProjectSettings(
        QString::fromUtf8("第一周验证任务"),
        sampling::SamplingMethod::kSimpleRandom,
        QJsonObject{{"sample_count", 1}, {"random_seed", 20260716}});
    result = service.SaveProject(project_path);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;

    service.Clear();
    ok = ExpectTrue(!service.HasRaster() && !service.HasStudyArea()
                        && service.project().samples.isEmpty(),
                    "clear should reset loaded task state") && ok;
    result = service.LoadProject(project_path);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(service.HasRaster() && service.HasStudyArea(),
                    "project load should restore both map layers") && ok;
    ok = ExpectTrue(service.project().task_name == QString::fromUtf8("第一周验证任务")
                        && service.project().samples.size() == 1
                        && service.project().samples[0].note == QString::fromUtf8("第一周闭环样本"),
                    "project load should restore task settings and samples") && ok;
    ok = ExpectTrue(!service.raster_display_data().preview.isNull()
                        && service.study_area_display_data().polygons.size() == 1,
                    "project load should rebuild display data") && ok;

    const QString preserved_task_name = service.project().task_name;
    const QString malformed_path = test_directory + "/malformed.rsvproj";
    QFile malformed_file(malformed_path);
    if (malformed_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        malformed_file.write("{broken");
        malformed_file.close();
    }
    result = service.LoadProject(malformed_path);
    ok = ExpectTrue(!result.ok && service.project().task_name == preserved_task_name
                        && service.HasRaster() && service.HasStudyArea(),
                    "failed project load should preserve active task") && ok;

    result = service.LoadRaster(raster_path, &raster_data);
    ok = ExpectTrue(result.ok && !service.HasStudyArea()
                        && service.project().samples.isEmpty()
                        && service.project().sample_path.isEmpty()
                        && service.project().sampling_method == sampling::SamplingMethod::kUnknown
                        && service.project().sampling_parameters.isEmpty(),
                    "replacing raster should invalidate ROI and sampling state") && ok;

    const QString stale_project_path = test_directory + "/stale-state.rsvproj";
    const QString exported_sample_path = test_directory + "/exported-samples.csv";
    const QString missing_sample_path = test_directory + "/missing-samples.csv";

    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before import transition test") && ok;
    result = service.ImportSamples(sample_path);
    ok = ExpectTrue(result.ok && service.project().sample_path == sample_path
                        && service.project().report_path.isEmpty()
                        && service.project().sampling_method == sampling::SamplingMethod::kUnknown
                        && service.project().sampling_parameters.isEmpty()
                        && service.project().samples.size() == 1,
                    "successful import should replace generated-sampling state") && ok;

    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before failed import test") && ok;
    sampling::ProjectData preserved_project = service.project();
    result = service.ImportSamples(missing_sample_path);
    ok = ExpectTrue(!result.ok && ProjectsEqual(service.project(), preserved_project),
                    "failed import should preserve project state") && ok;

    sampling::SimpleRandomSamplingParameters simple_random_parameters;
    simple_random_parameters.sample_count = 1;
    simple_random_parameters.random_seed = 20260721;
    simple_random_parameters.maximum_attempts = 10000;
    QVector<sampling::Sample> generated_samples;
    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before simple-random transition test") && ok;
    result = service.GenerateSimpleRandomSamples(
        simple_random_parameters, &generated_samples);
    ok = ExpectTrue(result.ok && !generated_samples.isEmpty()
                        && service.project().sample_path.isEmpty()
                        && service.project().report_path.isEmpty(),
                    "successful simple-random generation should clear prior output paths") && ok;

    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before failed simple-random test") && ok;
    preserved_project = service.project();
    sampling::SimpleRandomSamplingParameters invalid_simple_random_parameters;
    result = service.GenerateSimpleRandomSamples(
        invalid_simple_random_parameters, &generated_samples);
    ok = ExpectTrue(!result.ok && ProjectsEqual(service.project(), preserved_project),
                    "failed simple-random generation should preserve project state") && ok;

    sampling::SystematicSamplingParameters systematic_parameters;
    systematic_parameters.spacing_x = 500000.0;
    systematic_parameters.spacing_y = 500000.0;
    systematic_parameters.offset_x = 250000.0;
    systematic_parameters.offset_y = 250000.0;
    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before systematic transition test") && ok;
    result = service.GenerateSystematicSamples(
        systematic_parameters, &generated_samples);
    ok = ExpectTrue(result.ok && !generated_samples.isEmpty()
                        && service.project().sample_path.isEmpty()
                        && service.project().report_path.isEmpty(),
                    "successful systematic generation should clear prior output paths") && ok;

    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before failed systematic test") && ok;
    preserved_project = service.project();
    sampling::SystematicSamplingParameters invalid_systematic_parameters;
    result = service.GenerateSystematicSamples(
        invalid_systematic_parameters, &generated_samples);
    ok = ExpectTrue(!result.ok && ProjectsEqual(service.project(), preserved_project),
                    "failed systematic generation should preserve project state") && ok;

    sampling::StratifiedSamplingParameters stratified_parameters;
    stratified_parameters.sample_count = 4;
    stratified_parameters.allocation = sampling::StratumAllocation::kProportional;
    stratified_parameters.random_seed = 20260721;
    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before raster-stratified transition test") && ok;
    result = service.GenerateRasterStratifiedSamples(
        stratified_parameters, &generated_samples);
    ok = ExpectTrue(result.ok && generated_samples.size() == 4
                        && service.project().sample_path.isEmpty()
                        && service.project().report_path.isEmpty(),
                    "successful raster-stratified generation should clear prior output paths") && ok;

    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before failed raster-stratified test") && ok;
    preserved_project = service.project();
    sampling::StratifiedSamplingParameters invalid_stratified_parameters;
    result = service.GenerateRasterStratifiedSamples(
        invalid_stratified_parameters, &generated_samples);
    ok = ExpectTrue(!result.ok && ProjectsEqual(service.project(), preserved_project),
                    "failed raster-stratified generation should preserve project state") && ok;

    stratified_parameters.sample_count = 4;
    stratified_parameters.allocation = sampling::StratumAllocation::kEqual;
    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before external-stratified transition test") && ok;
    result = service.GenerateExternalStratifiedSamples(
        roi_path, "stratum", stratified_parameters, &generated_samples);
    ok = ExpectTrue(result.ok && generated_samples.size() == 4
                        && service.project().sample_path.isEmpty()
                        && service.project().report_path.isEmpty(),
                    "successful external-stratified generation should clear prior output paths") && ok;

    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before failed external-stratified test") && ok;
    preserved_project = service.project();
    result = service.GenerateExternalStratifiedSamples(
        roi_path, "stratum", invalid_stratified_parameters, &generated_samples);
    ok = ExpectTrue(!result.ok && ProjectsEqual(service.project(), preserved_project),
                    "failed external-stratified generation should preserve project state") && ok;

    ok = ExpectTrue(
             LoadStaleSamplingState(
                 &service, stale_project_path, raster_path, roi_path, sample_path),
             "stale project state should load before export transition test") && ok;
    const QVector<sampling::Sample> samples_to_export = service.project().samples;
    result = service.ExportSamples(exported_sample_path);
    QVector<sampling::Sample> exported_samples;
    const sampling::OperationResult import_exported_result =
        sampling::SampleIo::ImportCsv(exported_sample_path, &exported_samples);
    ok = ExpectTrue(result.ok && service.project().sample_path == exported_sample_path
                        && import_exported_result.ok
                        && SamplesEqual(exported_samples, samples_to_export),
                    "successful export should write current samples and update sample path") && ok;

    preserved_project = service.project();
    result = service.ExportSamples(QString());
    ok = ExpectTrue(!result.ok && ProjectsEqual(service.project(), preserved_project),
                    "failed export should preserve project state") && ok;

    QDir(test_directory).removeRecursively();
    return ok ? 0 : 1;
}
