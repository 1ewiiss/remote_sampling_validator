#include "src/core/cluster_layer.h"
#include "src/core/cluster_sampling.h"
#include "src/core/gdal_runtime.h"
#include "src/core/raster_reader.h"
#include "src/core/simple_random_sampling.h"
#include "src/core/stratified_sampling.h"
#include "src/core/systematic_sampling.h"
#include "src/core/vector_reader.h"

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
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
