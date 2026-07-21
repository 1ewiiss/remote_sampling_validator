#include "../src/core/batch_sampler.h"
#include "../src/core/cluster_layer.h"
#include "../src/core/cluster_sampling.h"
#include "../src/core/raster_reader.h"
#include "../src/core/sample_io.h"
#include "../src/core/sampling_factory.h"
#include "../src/core/vector_reader.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>

#include <cpl_conv.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QMap>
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
                      / "remote_sampling_validator_cluster_test";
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

bool CreateRaster(const QString& file_path) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    GDALDataset* dataset = driver == nullptr
                               ? nullptr
                               : driver->Create(file_path.toUtf8().constData(), 4, 4, 1,
                                                GDT_Int16, nullptr);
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
        -9999, 1, 2, 2,
        1, 1, 2, 2,
        1, 1, 2, 2,
        1, 1, 2, 2,
    };
    dataset->GetRasterBand(1)->SetNoDataValue(-9999.0);
    const CPLErr result = dataset->GetRasterBand(1)->RasterIO(
        GF_Write, 0, 0, 4, 4, const_cast<std::int16_t*>(values.data()), 4, 4,
        GDT_Int16, 0, 0, nullptr);
    GDALClose(dataset);
    return result == CE_None;
}

bool CreateRoi(
    const QString& file_path,
    double min_x = 0.0,
    double max_x = 4.0,
    double min_y = 0.0,
    double max_y = 4.0) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("ESRI Shapefile");
    GDALDataset* dataset = driver == nullptr
                               ? nullptr
                               : driver->Create(file_path.toUtf8().constData(), 0, 0, 0,
                                                GDT_Unknown, nullptr);
    if (dataset == nullptr) {
        return false;
    }
    OGRSpatialReference spatial_reference = ProjectedSpatialReference();
    OGRLayer* layer = dataset->CreateLayer("roi", &spatial_reference, wkbPolygon, nullptr);
    const OGRPolygon polygon = CreateRectangle(min_x, min_y, max_x, max_y);
    OGRFeature* feature = layer == nullptr
                              ? nullptr
                              : OGRFeature::CreateFeature(layer->GetLayerDefn());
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

bool AddCluster(OGRLayer* layer, const char* id, const OGRPolygon& polygon) {
    OGRFeature* feature = OGRFeature::CreateFeature(layer->GetLayerDefn());
    feature->SetField("cluster", id);
    feature->SetGeometry(&polygon);
    const OGRErr result = layer->CreateFeature(feature);
    OGRFeature::DestroyFeature(feature);
    return result == OGRERR_NONE;
}

bool CreateClusters(const QString& file_path, bool single_cluster = false) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("ESRI Shapefile");
    GDALDataset* dataset = driver == nullptr
                               ? nullptr
                               : driver->Create(file_path.toUtf8().constData(), 0, 0, 0,
                                                GDT_Unknown, nullptr);
    if (dataset == nullptr) {
        return false;
    }
    OGRSpatialReference spatial_reference = ProjectedSpatialReference();
    OGRLayer* layer = dataset->CreateLayer("clusters", &spatial_reference, wkbPolygon, nullptr);
    OGRFieldDefn field("cluster", OFTString);
    if (layer == nullptr || layer->CreateField(&field) != OGRERR_NONE) {
        GDALClose(dataset);
        return false;
    }
    const bool result = single_cluster
                            ? AddCluster(
                                  layer, "only",
                                  CreateRectangle(0.0, 0.0, 4.0, 4.0))
                            : AddCluster(
                                  layer, "west",
                                  CreateRectangle(0.0, 0.0, 2.0, 4.0))
                                  && AddCluster(
                                      layer, "east",
                                      CreateRectangle(2.0, 0.0, 4.0, 4.0));
    GDALClose(dataset);
    return result;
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
            || a.classified_label != b.classified_label
            || a.cluster_id != b.cluster_id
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
    const QString east_roi_path = directory + "/east_roi.shp";
    const QString tiny_roi_path = directory + "/tiny_roi.shp";
    const QString cluster_path = directory + "/clusters.shp";
    const QString single_cluster_path = directory + "/single_cluster.shp";
    if (!CreateRaster(raster_path) || !CreateRoi(roi_path)
        || !CreateRoi(east_roi_path, 2.0, 4.0)
        || !CreateRoi(tiny_roi_path, 0.1, 0.101, 0.1, 0.101)
        || !CreateClusters(cluster_path)
        || !CreateClusters(single_cluster_path, true)) {
        QDir(directory).removeRecursively();
        return 1;
    }

    sampling::RasterReader raster_reader;
    sampling::VectorReader roi_reader;
    sampling::ClusterLayer cluster_layer;
    bool ok = ExpectTrue(raster_reader.Open(raster_path).ok, "test raster should open");
    ok = ExpectTrue(
             roi_reader.OpenRoi(roi_path, raster_reader.info().projection_wkt).ok,
             "test ROI should open")
         && ok;
    ok = ExpectTrue(
             cluster_layer.Open(cluster_path, "cluster",
                                raster_reader.info().projection_wkt).ok,
             "cluster layer should open")
         && ok;
    ok = ExpectTrue(cluster_layer.ClusterCount() == 2,
                    "cluster layer should expose two available groups")
         && ok;

    sampling::ClusterSamplingParameters parameters;
    parameters.cluster_count = 1;
    parameters.samples_per_cluster = 5;
    parameters.random_seed = 20260721;
    sampling::ClusterSampling algorithm(
        &raster_reader, &roi_reader, &cluster_layer, parameters);
    QVector<sampling::Sample> first_samples;
    sampling::OperationResult result = algorithm.Generate(&first_samples);
    ok = ExpectTrue(result.ok && first_samples.size() == 5,
                    "one selected cluster should produce five samples")
         && ok;
    QString selected_cluster;
    for (int index = 0; index < first_samples.size(); ++index) {
        const sampling::Sample& sample = first_samples[index];
        if (selected_cluster.isEmpty()) {
            selected_cluster = sample.cluster_id;
        }
        int label = -1;
        bool is_no_data = false;
        double column = 0.0;
        double row = 0.0;
        ok = ExpectTrue(
                 sample.sample_id == index + 1
                     && sample.sampling_method == sampling::SamplingMethod::kCluster
                     && sample.cluster_id == selected_cluster
                     && cluster_layer.Contains(selected_cluster, sample.x, sample.y)
                     && roi_reader.Contains(sample.x, sample.y)
                     && raster_reader.GeoToPixel(sample.x, sample.y, &column, &row).ok
                     && raster_reader.GetPixelValue(
                            static_cast<int>(column), static_cast<int>(row),
                            &label, &is_no_data).ok
                     && !is_no_data && label == sample.classified_label,
                 "cluster sample should satisfy cluster, ROI, raster, and NoData rules")
             && ok;
    }

    QVector<sampling::Sample> repeated_samples;
    result = algorithm.Generate(&repeated_samples);
    ok = ExpectTrue(result.ok && SamplesEqual(first_samples, repeated_samples),
                    "fixed cluster seed should reproduce identical samples")
         && ok;

    parameters.cluster_count = 2;
    parameters.samples_per_cluster = 3;
    sampling::ClusterSampling all_clusters(
        &raster_reader, &roi_reader, &cluster_layer, parameters);
    QVector<sampling::Sample> all_samples;
    result = all_clusters.Generate(&all_samples);
    QMap<QString, int> counts;
    for (const sampling::Sample& sample : all_samples) {
        ++counts[sample.cluster_id];
    }
    ok = ExpectTrue(result.ok && all_samples.size() == 6 && counts.size() == 2
                        && counts.value("west") == 3 && counts.value("east") == 3,
                    "every selected cluster should receive the requested sample count")
         && ok;

    parameters.cluster_count = 3;
    sampling::ClusterSampling invalid_algorithm(
        &raster_reader, &roi_reader, &cluster_layer, parameters);
    QVector<sampling::Sample> preserved = first_samples;
    result = invalid_algorithm.Generate(&preserved);
    ok = ExpectTrue(!result.ok && SamplesEqual(preserved, first_samples),
                    "invalid cluster request should preserve output")
         && ok;
    ok = ExpectTrue(!sampling::ClusterLayer().Open(
                         cluster_path, "missing", raster_reader.info().projection_wkt).ok,
                    "missing cluster ID field should be rejected")
         && ok;

    int available_cluster_count = -1;
    result = sampling::SamplingFactory::CountAvailableClusters(
        cluster_path, "cluster", raster_reader.info().projection_wkt,
        &available_cluster_count);
    ok = ExpectTrue(result.ok && available_cluster_count == 2,
                    "factory should report unique available cluster IDs")
         && ok;
    int preserved_count = 77;
    result = sampling::SamplingFactory::CountAvailableClusters(
        cluster_path, "missing", raster_reader.info().projection_wkt,
        &preserved_count);
    ok = ExpectTrue(!result.ok && preserved_count == 77,
                    "failed cluster count should preserve output")
         && ok;

    sampling::SamplingParameters factory_parameters;
    factory_parameters.cluster_layer_path = cluster_path;
    factory_parameters.cluster_id_field = "cluster";
    factory_parameters.cluster_count = 2;
    factory_parameters.samples_per_cluster = 2;
    factory_parameters.random_seed = 20260721;
    QVector<sampling::Sample> factory_samples;
    result = sampling::SamplingFactory::Generate(
        sampling::SamplingMethod::kCluster,
        &raster_reader,
        &roi_reader,
        factory_parameters,
        &factory_samples);
    ok = ExpectTrue(result.ok && factory_samples.size() == 4,
                    "factory should generate cluster samples through the unified API")
         && ok;

    sampling::SamplingParameters batch_parameters;
    batch_parameters.sample_count = 2;
    batch_parameters.random_seed = 90210;
    QVector<sampling::BatchSamplingTask> batch_tasks;
    const QString output_directory = directory + "/batch_output";
    result = sampling::BatchSampler::Run(
        &raster_reader,
        QStringList{roi_path, directory + "/missing.shp", east_roi_path},
        output_directory,
        sampling::SamplingMethod::kSimpleRandom,
        batch_parameters,
        &batch_tasks);
    ok = ExpectTrue(!result.ok && batch_tasks.size() == 3,
                    "batch should report partial failure and preserve every task result")
         && ok;
    ok = ExpectTrue(
             batch_tasks[0].status == sampling::BatchTaskStatus::kCompleted
                 && batch_tasks[1].status == sampling::BatchTaskStatus::kFailed
                 && batch_tasks[2].status == sampling::BatchTaskStatus::kCompleted
                 && batch_tasks[0].progress == 100
                 && batch_tasks[1].progress == 100
                 && batch_tasks[2].progress == 100
                 && !batch_tasks[1].error_message.isEmpty(),
             "batch should continue after one ROI fails and record final status")
         && ok;
    for (int index : {0, 2}) {
        QVector<sampling::Sample> exported_samples;
        const sampling::OperationResult import_result = sampling::SampleIo::ImportCsv(
            batch_tasks[index].output_path, &exported_samples);
        ok = ExpectTrue(
                 QFileInfo::exists(batch_tasks[index].output_path)
                     && import_result.ok && exported_samples.size() == 2,
                 "completed batch task should write an importable sample CSV")
             && ok;
    }

    sampling::VectorReader tiny_roi_reader;
    sampling::ClusterLayer single_cluster_layer;
    ok = ExpectTrue(
             tiny_roi_reader.OpenRoi(
                 tiny_roi_path, raster_reader.info().projection_wkt).ok
                 && single_cluster_layer.Open(
                        single_cluster_path, "cluster",
                        raster_reader.info().projection_wkt).ok,
             "tiny ROI and its cluster layer should open")
         && ok;
    sampling::ClusterSamplingParameters tiny_parameters;
    tiny_parameters.cluster_count = 1;
    tiny_parameters.samples_per_cluster = 2;
    tiny_parameters.random_seed = 17;
    tiny_parameters.maximum_attempts_per_cluster = 1000;
    sampling::ClusterSampling tiny_algorithm(
        &raster_reader, &tiny_roi_reader, &single_cluster_layer,
        tiny_parameters);
    QVector<sampling::Sample> tiny_samples;
    result = tiny_algorithm.Generate(&tiny_samples);
    ok = ExpectTrue(result.ok && tiny_samples.size() == 2
                        && tiny_roi_reader.Contains(
                            tiny_samples[0].x, tiny_samples[0].y)
                        && tiny_roi_reader.Contains(
                            tiny_samples[1].x, tiny_samples[1].y),
                    "tiny ROI should sample from the cluster-ROI intersection extent")
         && ok;

    QDir(directory).removeRecursively();
    return ok ? 0 : 1;
}
