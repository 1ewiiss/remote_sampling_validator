#include "../src/core/data_service.h"
#include "../src/core/sampling_factory.h"
#include "../src/core/strata_layer.h"
#include "../src/core/stratified_sampling.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <set>
#include <utility>

#include <cpl_conv.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QByteArray>
#include <QDir>
#include <QMap>
#include <QString>
#include <QStringList>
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
                      / "remote_sampling_validator_stratified_test";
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

OGRSpatialReference ProjectedSpatialReference() {
    OGRSpatialReference spatial_reference;
    spatial_reference.importFromEPSG(3857);
    spatial_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    return spatial_reference;
}

bool CreateRaster(const QString& file_path) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    GDALDataset* dataset = driver == nullptr
                               ? nullptr
                               : driver->Create(file_path.toUtf8().constData(), 4, 4, 1, GDT_Int16, nullptr);
    if (dataset == nullptr) {
        return false;
    }
    double transform[6] = {0.0, 1.0, 0.0, 4.0, 0.0, -1.0};
    dataset->SetGeoTransform(transform);
    OGRSpatialReference spatial_reference = ProjectedSpatialReference();
    char* wkt = nullptr;
    spatial_reference.exportToWkt(&wkt);
    dataset->SetProjection(wkt);
    CPLFree(wkt);

    const std::array<std::int16_t, 16> values = {
        -9999, 1, 1, 1,
        1, 1, 1, 1,
        1, 1, 1, 1,
        2, 2, 2, 2,
    };
    dataset->GetRasterBand(1)->SetNoDataValue(-9999.0);
    const CPLErr result = dataset->GetRasterBand(1)->RasterIO(
        GF_Write, 0, 0, 4, 4, const_cast<std::int16_t*>(values.data()), 4, 4,
        GDT_Int16, 0, 0, nullptr);
    GDALClose(dataset);
    return result == CE_None;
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

bool CreateRoi(const QString& file_path) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("ESRI Shapefile");
    GDALDataset* dataset = driver == nullptr
                               ? nullptr
                               : driver->Create(file_path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (dataset == nullptr) {
        return false;
    }
    OGRSpatialReference spatial_reference = ProjectedSpatialReference();
    OGRLayer* layer = dataset->CreateLayer("roi", &spatial_reference, wkbPolygon, nullptr);
    const OGRPolygon polygon = CreateRectangle(0.0, 0.0, 4.0, 4.0);
    OGRFeature* feature = layer == nullptr ? nullptr : OGRFeature::CreateFeature(layer->GetLayerDefn());
    if (feature == nullptr) {
        GDALClose(dataset);
        return false;
    }
    feature->SetGeometry(&polygon);
    const OGRErr result = layer->CreateFeature(feature);
    OGRFeature::DestroyFeature(feature);
    GDALClose(dataset);
    return result == OGRERR_NONE;
}

bool AddStratum(OGRLayer* layer, const char* id, const OGRPolygon& polygon) {
    OGRFeature* feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
    feature->SetField("stratum", id);
    feature->SetGeometry(&polygon);
    const OGRErr result = layer->CreateFeature(feature);
    OGRFeature::DestroyFeature(feature);
    return result == OGRERR_NONE;
}

bool CreateExternalStrata(const QString& file_path) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("ESRI Shapefile");
    GDALDataset* dataset = driver == nullptr
                               ? nullptr
                               : driver->Create(file_path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr);
    if (dataset == nullptr) {
        return false;
    }
    OGRSpatialReference spatial_reference = ProjectedSpatialReference();
    OGRLayer* layer = dataset->CreateLayer("strata", &spatial_reference, wkbPolygon, nullptr);
    OGRFieldDefn field("stratum", OFTString);
    if (layer == nullptr || layer->CreateField(&field) != OGRERR_NONE) {
        GDALClose(dataset);
        return false;
    }
    const OGRPolygon left = CreateRectangle(0.0, 0.0, 1.0, 4.0);
    const OGRPolygon right = CreateRectangle(1.0, 0.0, 4.0, 4.0);
    const bool result = AddStratum(layer, "left", left) && AddStratum(layer, "right", right);
    GDALClose(dataset);
    return result;
}

QMap<QString, int> CountStrata(const QVector<sampling::Sample>& samples) {
    QMap<QString, int> counts;
    for (const sampling::Sample& sample : samples) {
        ++counts[sample.stratum_id];
    }
    return counts;
}

bool SamplesEqual(const QVector<sampling::Sample>& left, const QVector<sampling::Sample>& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (int index = 0; index < left.size(); ++index) {
        const sampling::Sample& a = left[index];
        const sampling::Sample& b = right[index];
        if (a.sample_id != b.sample_id || a.x != b.x || a.y != b.y
            || a.classified_label != b.classified_label || a.stratum_id != b.stratum_id
            || a.sampling_method != b.sampling_method) {
            return false;
        }
    }
    return true;
}

bool ValidateSamples(
    const QVector<sampling::Sample>& samples,
    const sampling::RasterReader& raster_reader,
    const sampling::VectorReader& roi_reader,
    const sampling::StrataLayer* strata_layer) {
    std::set<std::pair<double, double>> coordinates;
    for (int index = 0; index < samples.size(); ++index) {
        const sampling::Sample& sample = samples[index];
        int expected_label = -1;
        if (sample.sample_id != index + 1
            || sample.sampling_method != sampling::SamplingMethod::kStratified
            || sample.ground_truth_label != -1
            || sample.review_status != sampling::ReviewStatus::kPending
            || sample.quality_level != sampling::QualityLevel::kC
            || !roi_reader.Contains(sample.x, sample.y)
            || !raster_reader.GetValue(sample.x, sample.y, &expected_label).ok
            || expected_label == -9999
            || expected_label != sample.classified_label
            || std::fmod(sample.x, 1.0) != 0.5
            || std::fmod(sample.y, 1.0) != 0.5
            || !coordinates.insert({sample.x, sample.y}).second) {
            return false;
        }
        const QString expected_stratum = strata_layer == nullptr
                                             ? QString::number(sample.classified_label)
                                             : strata_layer->FindStratumId(sample.x, sample.y);
        if (sample.stratum_id != expected_stratum || expected_stratum.isEmpty()) {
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
    const QString strata_path = directory + "/strata.shp";
    if (!CreateRaster(raster_path) || !CreateRoi(roi_path) || !CreateExternalStrata(strata_path)) {
        QDir(directory).removeRecursively();
        return 1;
    }

    sampling::RasterReader raster_reader;
    sampling::VectorReader roi_reader;
    sampling::StrataLayer strata_layer;
    bool ok = ExpectTrue(raster_reader.Open(raster_path).ok, "test raster should open");
    ok = ExpectTrue(roi_reader.OpenRoi(roi_path, raster_reader.info().projection_wkt).ok,
                    "test ROI should open") && ok;
    ok = ExpectTrue(strata_layer.Open(strata_path, "stratum", raster_reader.info().projection_wkt).ok,
                    "external strata should open") && ok;
    QStringList field_names;
    ok = ExpectTrue(sampling::VectorReader::ReadFieldNames(strata_path, &field_names).ok
                        && field_names.contains("stratum"),
                    "vector field enumeration should expose the external stratum field") && ok;
    QStringList preserved_field_names = {"preserved"};
    ok = ExpectTrue(!sampling::VectorReader::ReadFieldNames(
                         directory + "/missing.shp", &preserved_field_names).ok
                        && preserved_field_names == QStringList{"preserved"},
                    "failed vector field enumeration should preserve existing output") && ok;
    int direct_value = -1;
    bool is_no_data = false;
    ok = ExpectTrue(raster_reader.GetPixelValue(0, 0, &direct_value, &is_no_data).ok
                        && is_no_data,
                    "direct raster pixel access should identify NoData") && ok;
    ok = ExpectTrue(raster_reader.GetPixelValue(0, 3, &direct_value).ok && direct_value == 2,
                    "direct raster pixel access should return the requested cell") && ok;
    ok = ExpectTrue(!raster_reader.GetPixelValue(4, 0, &direct_value).ok,
                    "direct raster pixel access should reject out-of-range cells") && ok;

    sampling::SamplingParameters ui_parameters;
    ui_parameters.sample_count = 5;
    ui_parameters.random_seed = 123456;
    QVector<sampling::Sample> factory_samples;
    sampling::OperationResult factory_result = sampling::SamplingFactory::Generate(
        sampling::SamplingMethod::kSimpleRandom,
        &raster_reader,
        &roi_reader,
        ui_parameters,
        &factory_samples);
    ok = ExpectTrue(factory_result.ok && factory_samples.size() == 5,
                    "sampling factory should map simple-random UI parameters") && ok;

    ui_parameters.x_spacing = 2.0;
    ui_parameters.y_spacing = 2.0;
    ui_parameters.use_random_start_offset = true;
    factory_result = sampling::SamplingFactory::Generate(
        sampling::SamplingMethod::kSystematic,
        &raster_reader,
        &roi_reader,
        ui_parameters,
        &factory_samples);
    ok = ExpectTrue(factory_result.ok && !factory_samples.isEmpty()
                        && factory_samples[0].sampling_method
                               == sampling::SamplingMethod::kSystematic,
                    "sampling factory should map systematic UI parameters") && ok;

    sampling::StratifiedSamplingParameters parameters;
    parameters.sample_count = 8;
    parameters.mode = sampling::StratificationMode::kRasterClass;
    parameters.allocation = sampling::StratumAllocation::kProportional;
    parameters.random_seed = 123456;
    sampling::StratifiedSampling proportional(
        &raster_reader, &roi_reader, nullptr, parameters);
    QVector<sampling::Sample> proportional_samples;
    sampling::OperationResult result = proportional.Generate(&proportional_samples);
    QVector<sampling::StratumPlanRow> proportional_plan;
    sampling::OperationResult plan_result = proportional.BuildPlan(&proportional_plan);
    const QMap<QString, int> proportional_counts = CountStrata(proportional_samples);
    ok = ExpectTrue(result.ok && proportional_samples.size() == 8
                        && plan_result.ok && proportional_plan.size() == 2
                        && proportional_counts.value("1") == 6
                        && proportional_counts.value("2") == 2
                        && ValidateSamples(proportional_samples, raster_reader, roi_reader, nullptr),
                    "proportional raster-class allocation should follow class pixel counts") && ok;

    ui_parameters.sample_count = 8;
    ui_parameters.stratification_source = sampling::StratificationSource::kClassificationMap;
    ui_parameters.allocation_method = sampling::AllocationMethod::kProportional;
    QVector<sampling::StratumPlanRow> factory_plan;
    factory_result = sampling::SamplingFactory::BuildStratumPlan(
        &raster_reader, &roi_reader, ui_parameters, &factory_plan);
    ok = ExpectTrue(factory_result.ok && factory_plan.size() == 2,
                    "sampling factory should provide the UI stratum plan") && ok;
    factory_result = sampling::SamplingFactory::Generate(
        sampling::SamplingMethod::kStratified,
        &raster_reader,
        &roi_reader,
        ui_parameters,
        &factory_samples);
    ok = ExpectTrue(factory_result.ok && factory_samples.size() == 8,
                    "sampling factory should map stratified UI parameters") && ok;

    parameters.allocation = sampling::StratumAllocation::kEqual;
    sampling::StratifiedSampling equal_first(&raster_reader, &roi_reader, nullptr, parameters);
    sampling::StratifiedSampling equal_second(&raster_reader, &roi_reader, nullptr, parameters);
    QVector<sampling::Sample> equal_samples;
    QVector<sampling::Sample> repeated_samples;
    result = equal_first.Generate(&equal_samples);
    const QMap<QString, int> equal_counts = CountStrata(equal_samples);
    ok = ExpectTrue(result.ok && equal_counts.value("1") == 4 && equal_counts.value("2") == 4,
                    "equal raster-class allocation should allocate evenly") && ok;
    result = equal_second.Generate(&repeated_samples);
    ok = ExpectTrue(result.ok && SamplesEqual(equal_samples, repeated_samples),
                    "fixed seed should reproduce stratified samples") && ok;

    parameters.sample_count = 12;
    sampling::StratifiedSampling redistributed(
        &raster_reader, &roi_reader, nullptr, parameters);
    QVector<sampling::Sample> redistributed_samples;
    result = redistributed.Generate(&redistributed_samples);
    const QMap<QString, int> redistributed_counts = CountStrata(redistributed_samples);
    ok = ExpectTrue(result.ok && redistributed_counts.value("1") == 8
                        && redistributed_counts.value("2") == 4,
                    "equal allocation should redistribute a small stratum's shortage") && ok;

    parameters.sample_count = 6;
    parameters.mode = sampling::StratificationMode::kExternalLayer;
    sampling::StratifiedSampling external(
        &raster_reader, &roi_reader, &strata_layer, parameters);
    QVector<sampling::Sample> external_samples;
    result = external.Generate(&external_samples);
    const QMap<QString, int> external_counts = CountStrata(external_samples);
    ok = ExpectTrue(result.ok && external_samples.size() == 6
                        && external_counts.value("left") == 3
                        && external_counts.value("right") == 3
                        && ValidateSamples(external_samples, raster_reader, roi_reader, &strata_layer),
                    "external strata should allocate and label samples by polygon") && ok;

    ui_parameters.sample_count = 6;
    ui_parameters.stratification_source = sampling::StratificationSource::kExternalLayer;
    ui_parameters.stratification_layer_path = strata_path;
    ui_parameters.stratification_field = "stratum";
    ui_parameters.allocation_method = sampling::AllocationMethod::kEqual;
    factory_result = sampling::SamplingFactory::BuildStratumPlan(
        &raster_reader, &roi_reader, ui_parameters, &factory_plan);
    ok = ExpectTrue(factory_result.ok && factory_plan.size() == 2,
                    "sampling factory should build an external-strata UI plan") && ok;
    QVector<sampling::StratumPlanRow> stale_factory_plan = factory_plan;
    ++stale_factory_plan[0].planned_sample_count;
    QVector<sampling::Sample> preserved_factory_samples(1);
    preserved_factory_samples[0].sample_id = 999;
    factory_result = sampling::SamplingFactory::Generate(
        sampling::SamplingMethod::kStratified,
        &raster_reader,
        &roi_reader,
        ui_parameters,
        &preserved_factory_samples,
        &stale_factory_plan);
    ok = ExpectTrue(!factory_result.ok && preserved_factory_samples.size() == 1
                        && preserved_factory_samples[0].sample_id == 999,
                    "stale UI stratum plan should fail without replacing samples") && ok;
    factory_result = sampling::SamplingFactory::Generate(
        sampling::SamplingMethod::kStratified,
        &raster_reader,
        &roi_reader,
        ui_parameters,
        &factory_samples,
        &factory_plan);
    ok = ExpectTrue(factory_result.ok && factory_samples.size() == 6
                        && CountStrata(factory_samples).value("left") == 3,
                    "sampling factory should generate external-strata UI samples") && ok;

    parameters.sample_count = 8;
    parameters.allocation = sampling::StratumAllocation::kProportional;
    sampling::StratifiedSampling external_proportional(
        &raster_reader, &roi_reader, &strata_layer, parameters);
    result = external_proportional.Generate(&external_samples);
    const QMap<QString, int> external_proportional_counts = CountStrata(external_samples);
    ok = ExpectTrue(result.ok && external_proportional_counts.value("left") == 2
                        && external_proportional_counts.value("right") == 6,
                    "external proportional allocation should follow covered pixel counts") && ok;

    QVector<sampling::Sample> preserved_samples(1);
    preserved_samples[0].sample_id = 999;
    parameters.sample_count = 16;
    parameters.allocation = sampling::StratumAllocation::kEqual;
    sampling::StratifiedSampling insufficient(
        &raster_reader, &roi_reader, &strata_layer, parameters);
    result = insufficient.Generate(&preserved_samples);
    ok = ExpectTrue(!result.ok && preserved_samples.size() == 1
                        && preserved_samples[0].sample_id == 999,
                    "insufficient candidates should fail without replacing output") && ok;
    ok = ExpectTrue(!insufficient.Generate(nullptr).ok, "null output should be rejected") && ok;

    sampling::StratifiedSamplingParameters invalid_parameters = parameters;
    invalid_parameters.sample_count = 1;
    invalid_parameters.mode = sampling::StratificationMode::kExternalLayer;
    sampling::StratifiedSampling missing_strata(
        &raster_reader, &roi_reader, nullptr, invalid_parameters);
    ok = ExpectTrue(!missing_strata.Generate(&preserved_samples).ok
                        && preserved_samples[0].sample_id == 999,
                    "external mode should require an open strata layer") && ok;

    sampling::DataService service;
    sampling::RasterDisplayData raster_display;
    sampling::StudyAreaDisplayData roi_display;
    ok = ExpectTrue(service.LoadRaster(raster_path, &raster_display).ok
                        && service.LoadStudyArea(roi_path, &roi_display).ok,
                    "service should load stratified sampling inputs") && ok;
    parameters.sample_count = 8;
    parameters.mode = sampling::StratificationMode::kRasterClass;
    parameters.allocation = sampling::StratumAllocation::kProportional;
    QVector<sampling::Sample> service_samples;
    result = service.GenerateRasterStratifiedSamples(parameters, &service_samples);
    ok = ExpectTrue(result.ok && service_samples.size() == 8
                        && service.project().samples.size() == 8
                        && service.project().sampling_method == sampling::SamplingMethod::kStratified,
                    "service should expose and persist raster stratified sampling") && ok;

    parameters.sample_count = 6;
    parameters.mode = sampling::StratificationMode::kExternalLayer;
    parameters.allocation = sampling::StratumAllocation::kEqual;
    result = service.GenerateExternalStratifiedSamples(
        strata_path, "stratum", parameters, &service_samples);
    ok = ExpectTrue(result.ok && CountStrata(service_samples).value("left") == 3
                        && service.project().sampling_parameters.value("strata_path").toString() == strata_path,
                    "service should expose external strata and persist its parameters") && ok;

    const QVector<sampling::Sample> project_samples = service.project().samples;
    const sampling::SamplingMethod project_method = service.project().sampling_method;
    const QJsonObject project_parameters = service.project().sampling_parameters;
    parameters.sample_count = 16;
    result = service.GenerateExternalStratifiedSamples(
        strata_path, "stratum", parameters, &service_samples);
    ok = ExpectTrue(!result.ok && SamplesEqual(service.project().samples, project_samples)
                        && service.project().sampling_method == project_method
                        && service.project().sampling_parameters == project_parameters,
                    "failed service generation should preserve project sampling state") && ok;

    QDir(directory).removeRecursively();
    return ok ? 0 : 1;
}
