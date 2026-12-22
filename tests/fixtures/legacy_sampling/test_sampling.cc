#include "src/core/atomic_output.h"
#include "src/core/dataset_inspector.h"
#include "src/core/vector_batch_processor.h"
#include "src/core/batch_report_generator.h"
#include "src/core/raster_batch_processor.h"
#include "src/core/sample_csv_stream.h"
#include "src/core/cluster_layer.h"
#include "src/core/cluster_sampling.h"
#include "src/core/gdal_runtime.h"
#include "src/core/raster_reader.h"
#include "src/core/simple_random_sampling.h"
#include "src/core/stratified_sampling.h"
#include "src/core/systematic_sampling.h"
#include "src/core/vector_reader.h"

#include <atomic>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRectF>
#include <QTemporaryDir>

namespace {

using namespace sampling;

void Require(bool condition, const char* diagnostic) {
    if (!condition) {
        throw std::runtime_error(diagnostic);
    }
}

void Check(const OperationResult& result) {
    if (!result.ok) {
        throw std::runtime_error(result.message.toStdString());
    }
}

void WriteRaster(const QString& path, std::vector<std::uint32_t> pixels,
                 std::optional<double> no_data = std::nullopt) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    Require(driver != nullptr, "GeoTIFF driver unavailable");
    const int width = static_cast<int>(pixels.size());
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> dataset(
        driver->Create(path.toUtf8().constData(), width, 1, 1, GDT_UInt32, nullptr),
        GDALClose);
    Require(dataset != nullptr, "Cannot create test raster");
    double affine[] = {500000.0, 10.0, 0.0, 3000000.0, 0.0, -10.0};
    OGRSpatialReference crs;
    Require(crs.importFromEPSG(32647) == OGRERR_NONE
                && dataset->SetSpatialRef(&crs) == CE_None
                && dataset->SetGeoTransform(affine) == CE_None,
            "Cannot set test raster projection and transform");
    auto* band = dataset->GetRasterBand(1);
    if (no_data) {
        Require(band->SetNoDataValue(*no_data) == CE_None, "Cannot set test NoData");
    }
    Require(band->RasterIO(GF_Write, 0, 0, width, 1, pixels.data(),
                           width, 1, GDT_UInt32, 0, 0) == CE_None,
            "Cannot write test raster");
}

void WriteRoi(const QString& path, const QVector<QRectF>& rectangles) {
    QJsonArray features;
    for (const QRectF& rectangle : rectangles) {
        const QJsonArray ring{
            QJsonArray{rectangle.left(), rectangle.top()},
            QJsonArray{rectangle.right(), rectangle.top()},
            QJsonArray{rectangle.right(), rectangle.bottom()},
            QJsonArray{rectangle.left(), rectangle.bottom()},
            QJsonArray{rectangle.left(), rectangle.top()},
        };
        QJsonArray coordinates;
        coordinates.append(ring);
        features.append(QJsonObject{
            {"type", "Feature"},
            {"properties", QJsonObject{{"cluster_id", "A"}}},
            {"geometry", QJsonObject{{"type", "Polygon"}, {"coordinates", coordinates}}},
        });
    }
    const QJsonObject crs{{"type", "name"}, {"properties", QJsonObject{{"name", "EPSG:32647"}}}};
    const auto json = QJsonDocument(QJsonObject{
        {"type", "FeatureCollection"}, {"crs", crs}, {"features", features},
    }).toJson();
    QFile file(path);
    Require(file.open(QIODevice::WriteOnly) && file.write(json) == json.size(), "Cannot write test ROI");
}

void CheckInvalidClassification(const SamplingEngine& engine) {
    QVector<Sample> samples(1);
    samples[0].sample_id = 99;
    const auto result = engine.Generate(&samples);
    Require(!result.ok && result.message.contains("signed 32-bit range"),
            "Sampling swallowed an invalid classification value");
    Require(samples.size() == 1 && samples[0].sample_id == 99, "Failure replaced prior samples");
}

void CheckBatchClip(const QTemporaryDir& temp, const QString& roi) {
    BatchJobRequest request;
    request.operation = BatchOperation::kClip;
    request.input_path = temp.filePath("masked.tif");
    request.output_path = temp.filePath("clipped.tif");
    request.source_crs = "EPSG:4326";
    request.target_crs = "invalid disabled field";
    request.resampling = RasterResampling::kBilinear;
    request.study_area_path = roi;
    WriteRaster(request.input_path, {1, 7, 255}, 255);
    using Dataset = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
    Dataset source(static_cast<GDALDataset*>(GDALOpen(request.input_path.toUtf8(), GA_Update)), GDALClose);
    Require(source && source->CreateMaskBand(GMF_PER_DATASET) == CE_None, "Cannot create test mask");
    unsigned char mask[] = {255, 0, 255};
    Require(source->GetRasterBand(1)->GetMaskBand()->RasterIO(
        GF_Write, 0, 0, 3, 1, mask, 3, 1, GDT_Byte, 0, 0) == CE_None, "Cannot write test mask");
    source.reset();
    const auto result = RasterBatchProcessor::Run(request, {}, {});
    Require(result.status == BatchJobStatus::kCompleted, result.error_message.toUtf8().constData());
    Dataset clipped(static_cast<GDALDataset*>(GDALOpen(request.output_path.toUtf8(), GA_ReadOnly)), GDALClose);
    OGRSpatialReference expected;
    Require(expected.importFromEPSG(32647) == OGRERR_NONE && clipped && clipped->GetSpatialRef()
                && clipped->GetSpatialRef()->IsSame(&expected) && clipped->GetRasterCount() == 1
                && clipped->GetRasterXSize() == 3 && clipped->GetRasterYSize() == 1, "Wrong clip CRS or size");
    auto* band = clipped->GetRasterBand(1);
    Require(band->GetNoDataValue() == 255 && band->GetMaskBand()->RasterIO(
        GF_Read, 0, 0, 3, 1, mask, 3, 1, GDT_Byte, 0, 0) == CE_None
        && mask[0] && !mask[1] && !mask[2], "Clip lost source mask or NoData");
    request.operation = BatchOperation::kReproject;
    request.target_crs = "EPSG:3857";
    Require(RasterBatchProcessor::Run(request, {}, {}).status == BatchJobStatus::kFailed,
            "Classification reprojection accepted bilinear interpolation");
}

void CheckBatchReport(const QTemporaryDir& temp, bool mixed) {
    const auto input = temp.filePath(mixed ? "mixed.csv" : "single.csv");
    SampleCsvStreamWriter writer;
    Check(writer.Open(input));
    for (int i = 0; i < 6; ++i) {
        Sample sample;
        sample.sample_id = i + 1;
        sample.sampling_method = i < 4 || (mixed && i == 5)
            ? SamplingMethod::kStratified : SamplingMethod::kSimpleRandom;
        sample.review_status = i == 0 ? ReviewStatus::kPending : ReviewStatus::kAccepted;
        sample.ground_truth_label = i == 1 ? -1 : i % 2;
        sample.classified_label = i == 3 ? -1 : i % 2;
        if (i == 2) {
            sample.quality_score = 0;
            sample.quality_level = QualityLevel::kE;
        }
        Check(writer.Write(sample));
    }
    Check(writer.Commit());
    QVector<BatchReportTask> tasks;
    Check(BatchReportGenerator::Run({input}, temp.path(), &tasks));
    Require(tasks.size() == 1 && tasks.first().total_samples == 6
                && tasks.first().confirmed_samples == 2 && !tasks.first().exclusion_summary.isEmpty(),
            "Incorrect streamed report filtering");
    QFile report(tasks.first().output_path);
    Require(report.open(QIODevice::ReadOnly), "Cannot read batch report");
    const auto csv = report.readAll();
    Require(csv.contains(mixed ? "sampling_method,unknown" : "sampling_method,simple_random")
                && csv.contains("overall_accuracy,1") && csv.contains("total_samples,6"),
            "Incorrect report metadata or accuracy");
}

void CheckBatchPaths(const QTemporaryDir& temp) {
    BatchJobRequest report;
    report.operation = BatchOperation::kAccuracyReport;
    report.dataset_type = BatchDatasetType::kCsv;
    report.input_path = temp.filePath("single.csv");
    report.output_path = temp.path();
    const auto csv = temp.filePath("001_single_accuracy_report.csv");
    QStringList existing;
    Check(DatasetInspector::ValidateBatchPaths({report}, &existing));
    Require(existing == QStringList{csv}, "Did not find previously generated report");
    Require(!DatasetInspector::ValidateBatchPaths({report}).ok, "Unapproved overwrite accepted");
    report.approved_outputs = existing;
    Check(DatasetInspector::ValidateBatchPaths({report}));
    BatchJobRequest reader;
    reader.input_path = csv;
#ifdef _WIN32
    reader.input_path = reader.input_path.toUpper();
#endif
    Require(!DatasetInspector::ValidateBatchPaths({report, reader}, &existing).ok,
            "Output can overwrite a different input");
    Require(!DatasetInspector::ValidateBatchPaths({report, report}, &existing).ok,
            "Duplicate output accepted");
    reader.operation = BatchOperation::kSample;
    reader.input_path = temp.filePath("classes.tif");
    reader.study_area_path = temp.filePath("full.geojson");
    reader.output_path = temp.filePath("job_000001");
    report.input_path = temp.filePath("job_000001/001_full_samples.csv");
    Require(!DatasetInspector::ValidateBatchPaths({reader, report}, &existing).ok,
            "Actual samples CSV missed in directory collision check");
    report.operation = BatchOperation::kReproject;
    report.output_path = reader.study_area_path;
    report.input_path = temp.filePath("other.geojson");
    Require(!DatasetInspector::ValidateBatchPaths({report, reader}, &existing).ok,
            "ROI can be overwritten by another job");
    reader.sampling_method = SamplingMethod::kCluster;
    reader.sampling_parameters.cluster_layer_path = temp.filePath("clusters.gpkg");
    report.output_path = reader.sampling_parameters.cluster_layer_path;
    Require(!DatasetInspector::ValidateBatchPaths({reader, report}, &existing).ok,
            "Cluster layer not protected");
}

void CheckVectorPublication(const QTemporaryDir& temp, const QString& roi) {
    auto write = [](const QString& path, const QByteArray& bytes) {
        QFile file(path);
        Require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Fixture write");
    };
    auto read = [](const QString& path) {
        QFile file(path);
        Require(file.open(QIODevice::ReadOnly), "Fixture lost");
        return file.readAll();
    };
    const QString base = temp.filePath("same.name");
    write(base + ".tif", "raster");
    write(base + ".json", "project");
    write(base + ".shp.xml", "old metadata");
    AtomicOutput output;
    Check(AtomicOutput::Create(base + ".shp", true, &output));
    for (const auto& member : ShapefilePaths(output.temporary_path())) write(member, "new");
    Check(output.Commit());
    Require(read(base + ".tif") == "raster" && read(base + ".json") == "project"
                && read(base + ".shp.xml") == "new", "Shapefile affected unrelated files or metadata");

    BatchJobRequest request;
    request.operation = BatchOperation::kReproject;
    request.dataset_type = BatchDatasetType::kVector;
    request.input_path = temp.filePath("long_field.geojson");
    auto content = read(roi);
    Require(content.contains("cluster_id"), "Missing test properties");
    content.replace("cluster_id", "very_long_column");
    write(request.input_path, content);
    request.target_crs = "EPSG:32647";
    request.output_path = temp.filePath("fallback.shp");
    auto resolved = request;
    Check(VectorBatchProcessor::ResolveOutput(&resolved));
    Require(resolved.output_path == temp.filePath("fallback.gpkg"), "Incorrect fallback path");
    write(resolved.output_path, "original");
    Require(VectorBatchProcessor::Run(request, {}, {}).status == BatchJobStatus::kFailed
                && read(resolved.output_path) == "original", "Unconfirmed fallback was overwritten");
    resolved.approved_outputs.append(resolved.output_path);
    const auto result = VectorBatchProcessor::Run(resolved, {}, {});
    Require(result.status == BatchJobStatus::kCompleted && read(resolved.output_path) != "original",
            "Confirmed GeoPackage publication failed");
}

class PixelProbe : public SamplingEngine {
public:
    explicit PixelProbe(const RasterReader* raster) : SamplingEngine(raster, nullptr) {}
    using SamplingEngine::BuildSample;
    OperationResult Generate(QVector<Sample>*) const override { return OperationResult::Ok(); }
};

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    try {
        EnsureGdalInitialized();
        QTemporaryDir temp;
        Require(temp.isValid(), "Cannot create fixture directory");
        constexpr std::uint32_t wide_code = 2147483648U;
        const QString raster_path = temp.filePath("classes.tif");
        const QString split_path = temp.filePath("split.geojson");
        const QString full_path = temp.filePath("full.geojson");
        const QString middle_path = temp.filePath("middle.geojson");
        WriteRaster(raster_path, {1, wide_code, 2});
        WriteRoi(split_path, {{500000.0, 2999990.0, 10.0, 10.0}, {500020.0, 2999990.0, 10.0, 10.0}});
        WriteRoi(full_path, {{500000.0, 2999990.0, 30.0, 10.0}});
        WriteRoi(middle_path, {{500011.0, 2999991.0, 8.0, 8.0}});

        RasterReader raster;
        VectorReader split_roi, full_roi, middle_roi;
        Check(raster.Open(raster_path));
        Check(split_roi.OpenRoi(split_path));
        Check(full_roi.OpenRoi(full_path));
        Check(middle_roi.OpenRoi(middle_path));

        const StratifiedSampling stratified(&raster, &split_roi, nullptr, {2});
        QVector<StratumPlanRow> plan;
        Check(stratified.BuildPlan(&plan));
        Require(plan.size() == 2, "An invalid pixel outside the ROI affected the stratified plan");
        QVector<Sample> samples;
        Check(stratified.GenerateWithPlan(&samples, &plan));
        std::set<int> labels;
        for (const auto& sample : samples) {
            labels.insert(sample.classified_label);
        }
        Require(samples.size() == 2 && labels == std::set<int>({1, 2}),
                "Stratified sampling used a pixel outside the split ROI");
        std::cout << "PASS stratification ignores an invalid pixel between disjoint ROI parts\n";

        CheckInvalidClassification(StratifiedSampling(&raster, &full_roi, nullptr, {2}));
        CheckInvalidClassification(SimpleRandomSampling(&raster, &middle_roi, {1, 47, 10}));
        const SystematicSamplingParameters regular_grid{10.0, 10.0, 5.0, 5.0};
        CheckInvalidClassification(SystematicSampling(&raster, &full_roi, regular_grid));
        ClusterLayer clusters;
        Check(clusters.Open(middle_path, "cluster_id", raster.info().projection_wkt));
        CheckInvalidClassification(ClusterSampling(&raster, &middle_roi, &clusters, {1, 1, 47, 10}));
        std::cout << "PASS all four sampling methods propagate in-ROI classification errors\n";

        const QString nodata_path = temp.filePath("nodata.tif");
        WriteRaster(nodata_path, {1, wide_code, 2}, wide_code);
        RasterReader nodata_raster;
        Check(nodata_raster.Open(nodata_path));
        QMap<int, qint64> counts;
        Check(nodata_raster.CollectClassCounts(&counts, 2));
        Require(counts.size() == 2 && counts.value(1) == 1 && counts.value(2) == 1,
                "Class count scan included NoData or lost a valid class");
        const auto prior_counts = counts;
        Require(!nodata_raster.CollectClassCounts(&counts, 1).ok && counts == prior_counts,
                "Class limit failed to stop the scan or replaced prior counts");
        const std::atomic_bool cancelled{true};
        Require(!nodata_raster.CollectClassCounts(&counts, 2, &cancelled).ok && counts == prior_counts,
                "Cancelled scan published incomplete class counts");
        std::cout << "PASS bounded and cancellable classification scan preserves prior counts\n";
        Check(SystematicSampling(&nodata_raster, &full_roi, regular_grid).Generate(&samples));
        Require(samples.size() == 2, "Systematic sampling did not skip NoData");
        PixelProbe probe(&raster);
        std::optional<Sample> point = samples[0];
        Check(probe.BuildSample(1e20, 2999995.0, 1, SamplingMethod::kSystematic, &point));
        Require(!point, "Coordinate outside the integer pixel range was sampled");
        const auto tiny_spacing = SystematicSamplingParameters{
            std::numeric_limits<double>::min(), 10.0, 0.0, 5.0
        };
        const auto oversized = SystematicSampling(&raster, &full_roi, tiny_spacing).Generate(&samples);
        Require(!oversized.ok && oversized.message.contains("ten-million-position limit"),
                "Oversized systematic grid did not fail before integer conversion");

        const QString large_path = temp.filePath("large.geojson");
        WriteRoi(large_path, {{500000.0, 2999990.0, 1e12, 10.0}});
        VectorReader large_roi;
        Check(large_roi.OpenRoi(large_path));
        PixelMask mask;
        Check(large_roi.BuildPixelMask(raster.info(), &mask));
        Require(mask.width == 3 && mask.height == 1 && mask.IsInside(1, 0),
                "A huge overlapping ROI lost the in-raster pixels");
        const QString outside_path = temp.filePath("outside.geojson");
        WriteRoi(outside_path, {{1e12, 2999990.0, 30.0, 10.0}});
        VectorReader outside;
        Check(outside.OpenRoi(outside_path));
        Check(outside.BuildPixelMask(raster.info(), &mask));
        Require(mask.data.empty(), "A distant ROI was clipped into the raster");
        std::cout << "PASS NoData and out-of-range coordinates are skipped or bounded correctly\n";
        CheckBatchClip(temp, full_path);
        CheckBatchReport(temp, false);
        CheckBatchReport(temp, true);
        CheckBatchPaths(temp);
        CheckVectorPublication(temp, full_path);
        std::cout << "PASS input conflicts, existing CSV, Shapefile members and GeoPackage fallback\n";
        std::cout << "PASS batch CRS, mask, NoData, classification and streaming accuracy\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
