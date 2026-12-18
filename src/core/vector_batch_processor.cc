#include "vector_batch_processor.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include <cpl_error.h>
#include <cpl_string.h>
#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogrsf_frmts.h>

#include <QElapsedTimer>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QSet>
#include <QUuid>

#include "atomic_output.h"
#include "dataset_inspector.h"
#include "gdal_runtime.h"

namespace sampling {
namespace {

struct DatasetCloser {
    void operator()(GDALDataset* dataset) const {
        if (dataset != nullptr) {
            GDALClose(dataset);
        }
    }
};

struct TranslateOptionsCloser {
    void operator()(GDALVectorTranslateOptions* options) const {
        if (options != nullptr) {
            GDALVectorTranslateOptionsFree(options);
        }
    }
};

using DatasetPtr = std::unique_ptr<GDALDataset, DatasetCloser>;
using TranslateOptionsPtr =
    std::unique_ptr<GDALVectorTranslateOptions, TranslateOptionsCloser>;

class TemporaryFileGuard {
public:
    explicit TemporaryFileGuard(QString path) : path_(std::move(path)) {}
    ~TemporaryFileGuard() {
        if (!path_.isEmpty()) {
            QFile::remove(path_);
        }
    }

private:
    QString path_;
};

QString GdalError(const QString& fallback) {
    const char* message = CPLGetLastErrorMsg();
    return message == nullptr || *message == '\0'
               ? fallback
               : fallback + ": " + QString::fromUtf8(message);
}

BatchJobResult Finish(
    BatchJobResult result,
    BatchJobStatus status,
    const QString& error,
    const QElapsedTimer& timer) {
    result.status = status;
    result.error_message = error;
    result.elapsed_milliseconds = timer.elapsed();
    return result;
}

void Report(
    const BatchJobRequest& request,
    int percent,
    const QString& stage,
    const std::function<void(const BatchProgress&)>& progress) {
    if (!progress) {
        return;
    }
    BatchProgress update;
    update.job_id = request.id;
    update.percent = std::clamp(percent, 0, 100);
    update.stage = stage;
    progress(update);
}

QString DriverForPath(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "shp") {
        return "ESRI Shapefile";
    }
    if (suffix == "gpkg") {
        return "GPKG";
    }
    if (suffix == "geojson" || suffix == "json") {
        return "GeoJSON";
    }
    return QString();
}

QString GeoPackageFallbackPath(const QString& requested_path) {
    const QFileInfo info(requested_path);
    return info.dir().filePath(info.completeBaseName() + ".gpkg");
}

struct SourceSchema {
    int layer_count = 0;
    bool shapefile_compatible = true;
    QString incompatibility;
    QString first_crs;
};

OperationResult InspectSourceSchema(
    GDALDataset* source,
    SourceSchema* schema) {
    SourceSchema next;
    next.layer_count = source->GetLayerCount();
    if (next.layer_count <= 0) {
        return OperationResult::Fail("Vector source has no layers");
    }
    if (next.layer_count > 1) {
        next.shapefile_compatible = false;
        next.incompatibility =
            "Shapefile cannot preserve multiple source layers";
    }

    for (int layer_index = 0;
         layer_index < next.layer_count;
         ++layer_index) {
        OGRLayer* layer = source->GetLayer(layer_index);
        if (layer == nullptr || layer->GetLayerDefn() == nullptr) {
            return OperationResult::Fail("Vector source layer is invalid");
        }
        const OGRSpatialReference* reference = layer->GetSpatialRef();
        if (reference == nullptr) {
            return OperationResult::Fail("Vector source layer has no CRS");
        }
        if (layer_index == 0) {
            char* wkt = nullptr;
            if (reference->exportToWkt(&wkt) != OGRERR_NONE || wkt == nullptr) {
                CPLFree(wkt);
                return OperationResult::Fail(
                    "Vector source CRS cannot be exported");
            }
            next.first_crs = QString::fromUtf8(wkt);
            CPLFree(wkt);
        }

        QSet<QByteArray> truncated_names;
        OGRFeatureDefn* definition = layer->GetLayerDefn();
        for (int field_index = 0;
             field_index < definition->GetFieldCount();
             ++field_index) {
            OGRFieldDefn* field = definition->GetFieldDefn(field_index);
            if (field == nullptr) {
                return OperationResult::Fail("Vector source field is invalid");
            }
            const QByteArray name(field->GetNameRef());
            const QByteArray truncated = name.left(10).toLower();
            if (name.size() > 10 || truncated_names.contains(truncated)) {
                next.shapefile_compatible = false;
                if (next.incompatibility.isEmpty()) {
                    next.incompatibility =
                        "Shapefile field names would be truncated or collide";
                }
            }
            truncated_names.insert(truncated);
        }
    }
    *schema = next;
    return OperationResult::Ok();
}

OperationResult ValidateReference(
    const OGRSpatialReference* actual,
    const QString& expected) {
    if (actual == nullptr) {
        return OperationResult::Fail("Vector output layer has no CRS");
    }
    OGRSpatialReference target;
    target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    if (target.SetFromUserInput(expected.toUtf8().constData()) != OGRERR_NONE) {
        return OperationResult::Fail("Expected vector CRS is invalid");
    }
    std::unique_ptr<OGRSpatialReference> actual_copy(actual->Clone());
    if (actual_copy == nullptr) {
        return OperationResult::Fail("Vector output CRS cannot be cloned");
    }
    actual_copy->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    if (actual_copy->IsSame(&target) == FALSE) {
        return OperationResult::Fail(
            "Vector output CRS does not match the requested CRS");
    }
    return OperationResult::Ok();
}

OperationResult ValidateOutput(
    const QString& path,
    int expected_layers,
    const QString& expected_crs,
    const BatchCancellationToken& cancellation,
    qint64* processed_count,
    bool* cancelled) {
    *cancelled = false;
    const QByteArray path_utf8 = QFileInfo(path).absoluteFilePath().toUtf8();
    DatasetPtr output(static_cast<GDALDataset*>(GDALOpenEx(
        path_utf8.constData(),
        GDAL_OF_READONLY | GDAL_OF_VECTOR,
        nullptr,
        nullptr,
        nullptr)));
    if (output == nullptr) {
        return OperationResult::Fail(
            GdalError("Cannot reopen temporary vector output"));
    }
    if (output->GetLayerCount() != expected_layers) {
        return OperationResult::Fail(
            "Vector output did not preserve every source layer");
    }

    qint64 count = 0;
    for (int layer_index = 0;
         layer_index < output->GetLayerCount();
         ++layer_index) {
        if (cancellation.IsCancelled()) {
            *cancelled = true;
            return OperationResult::Fail("Vector validation was cancelled");
        }
        OGRLayer* layer = output->GetLayer(layer_index);
        if (layer == nullptr || layer->GetLayerDefn() == nullptr) {
            return OperationResult::Fail("Vector output layer is invalid");
        }
        const OperationResult reference_result =
            ValidateReference(layer->GetSpatialRef(), expected_crs);
        if (!reference_result.ok) {
            return reference_result;
        }

        layer->ResetReading();
        while (OGRFeature* feature = layer->GetNextFeature()) {
            std::unique_ptr<OGRFeature, decltype(&OGRFeature::DestroyFeature)>
                feature_guard(feature, &OGRFeature::DestroyFeature);
            OGRGeometry* geometry = feature->GetGeometryRef();
            if (geometry == nullptr || geometry->IsEmpty()) {
                return OperationResult::Fail(
                    "Vector output contains a null or empty geometry");
            }
            OGREnvelope envelope;
            geometry->getEnvelope(&envelope);
            if (!std::isfinite(envelope.MinX)
                || !std::isfinite(envelope.MaxX)
                || !std::isfinite(envelope.MinY)
                || !std::isfinite(envelope.MaxY)) {
                return OperationResult::Fail(
                    "Vector output contains a non-finite geometry");
            }
            if (geometry->IsValid() == FALSE) {
                return OperationResult::Fail(
                    "Vector output contains an invalid geometry");
            }
            ++count;
            if (count % 256 == 0 && cancellation.IsCancelled()) {
                *cancelled = true;
                return OperationResult::Fail(
                    "Vector validation was cancelled");
            }
        }
    }
    *processed_count = count;
    return OperationResult::Ok();
}

struct ProgressContext {
    const BatchJobRequest* request = nullptr;
    const BatchCancellationToken* cancellation = nullptr;
    const std::function<void(const BatchProgress&)>* progress = nullptr;
    bool callback_failed = false;
};

int TranslateProgress(double complete, const char*, void* user_data) {
    ProgressContext* context = static_cast<ProgressContext*>(user_data);
    if (context == nullptr || context->request == nullptr
        || context->cancellation == nullptr || context->progress == nullptr) {
        return FALSE;
    }
    try {
        Report(
            *context->request,
            static_cast<int>(std::lround(complete * 90.0)),
            "Translating vector layers",
            *context->progress);
    } catch (...) {
        context->callback_failed = true;
        return FALSE;
    }
    return context->cancellation->IsCancelled() ? FALSE : TRUE;
}

}  // namespace

OperationResult VectorBatchProcessor::ResolveOutput(BatchJobRequest* request) {
    const QString driver = DriverForPath(request->output_path);
    if (driver != "ESRI Shapefile" && driver != "GeoJSON") return OperationResult::Ok();
    EnsureGdalInitialized();
    DatasetPtr source(static_cast<GDALDataset*>(GDALOpenEx(
        request->input_path.toUtf8().constData(), GDAL_OF_READONLY | GDAL_OF_VECTOR,
        nullptr, nullptr, nullptr)));
    if (!source) return OperationResult::Fail(GdalError("Cannot open source vector dataset"));
    SourceSchema schema;
    const auto result = InspectSourceSchema(source.get(), &schema);
    if (!result.ok) return result;
    if ((driver == "ESRI Shapefile" && !schema.shapefile_compatible)
        || (driver == "GeoJSON" && schema.layer_count > 1)) {
        request->output_path = GeoPackageFallbackPath(request->output_path);
    }
    return OperationResult::Ok();
}

BatchJobResult VectorBatchProcessor::Run(
    const BatchJobRequest& raw_request,
    const BatchCancellationToken& cancellation,
    const std::function<void(const BatchProgress&)>& progress) {
    const auto request = EffectiveBatchRequest(raw_request);
    QElapsedTimer timer;
    timer.start();
    BatchJobResult result;
    result.job_id = request.id;
    result.status = BatchJobStatus::kRunning;
    result.input_path = request.input_path;
    result.output_path = request.output_path;

    if (cancellation.IsCancelled()) {
        return Finish(result, BatchJobStatus::kCancelled, QString(), timer);
    }
    if (request.dataset_type != BatchDatasetType::kVector) {
        return Finish(
            result, BatchJobStatus::kFailed,
            "Vector processor requires a vector request", timer);
    }
    if (request.operation != BatchOperation::kClip
        && request.operation != BatchOperation::kReproject
        && request.operation != BatchOperation::kProcess) {
        return Finish(
            result, BatchJobStatus::kFailed,
            "Vector processor does not support this operation", timer);
    }

    try {
        Report(request, 0, "Inspecting vector schema", progress);
    } catch (...) {
        return Finish(
            result, BatchJobStatus::kFailed,
            "Vector progress callback failed", timer);
    }
    EnsureGdalInitialized();
    const QByteArray input_utf8 =
        QFileInfo(request.input_path).absoluteFilePath().toUtf8();
    DatasetPtr source(static_cast<GDALDataset*>(GDALOpenEx(
        input_utf8.constData(),
        GDAL_OF_READONLY | GDAL_OF_VECTOR,
        nullptr,
        nullptr,
        nullptr)));
    if (source == nullptr) {
        return Finish(
            result, BatchJobStatus::kFailed,
            GdalError("Cannot open source vector dataset"), timer);
    }

    SourceSchema schema;
    const OperationResult schema_result =
        InspectSourceSchema(source.get(), &schema);
    if (!schema_result.ok) {
        return Finish(
            result, BatchJobStatus::kFailed, schema_result.message, timer);
    }

    QString actual_output = request.output_path;
    QString driver = DriverForPath(actual_output);
    if (driver.isEmpty()) {
        return Finish(
            result, BatchJobStatus::kFailed,
            "Unsupported vector output format", timer);
    }
    if (driver == "ESRI Shapefile" && !schema.shapefile_compatible) {
        actual_output = GeoPackageFallbackPath(actual_output);
        driver = "GPKG";
        result.output_path = actual_output;
        result.warnings.push_back(
            schema.incompatibility + "; output changed to GeoPackage");
    }
    if (driver == "GeoJSON" && schema.layer_count > 1) {
        actual_output = GeoPackageFallbackPath(actual_output);
        driver = "GPKG";
        result.output_path = actual_output;
        result.warnings.push_back(
            "GeoJSON cannot preserve multiple layers; output changed to GeoPackage");
    }

    BatchJobRequest validated_request = request;
    validated_request.output_path = actual_output;
    QStringList preflight_warnings;
    const OperationResult preflight =
        DatasetInspector::ValidateRequest(
            validated_request, &preflight_warnings);
    result.warnings += preflight_warnings;
    if (!preflight.ok) {
        return Finish(
            result, BatchJobStatus::kFailed, preflight.message, timer);
    }
    if (cancellation.IsCancelled()) {
        return Finish(result, BatchJobStatus::kCancelled, QString(), timer);
    }

    const QString expected_crs = request.target_crs.trimmed().isEmpty()
                                     ? schema.first_crs
                                     : request.target_crs;
    // Treat a Shapefile and every sidecar as one transaction; a cancelled or
    // failed translate cannot leave a mixed-generation dataset behind.
    AtomicOutput atomic_output;
    const bool shapefile_set = driver == "ESRI Shapefile";
    const OperationResult atomic_result = AtomicOutput::Create(
        actual_output, shapefile_set, &atomic_output);
    if (!atomic_result.ok) {
        return Finish(
            result, BatchJobStatus::kFailed, atomic_result.message, timer);
    }

    CPLStringList arguments;
    QByteArray driver_utf8 = driver.toUtf8();
    arguments.AddString("-f");
    arguments.AddString(driver_utf8.constData());
    QByteArray target_crs_utf8;
    if (!request.target_crs.trimmed().isEmpty()) {
        target_crs_utf8 = request.target_crs.toUtf8();
        arguments.AddString("-t_srs");
        arguments.AddString(target_crs_utf8.constData());
    }
    QByteArray clip_utf8;
    if (request.operation == BatchOperation::kClip
        || request.clip_mode != BatchClipMode::kNone) {
        clip_utf8 = QFileInfo(request.study_area_path)
                        .absoluteFilePath().toUtf8();
        arguments.AddString("-clipsrc");
        arguments.AddString(clip_utf8.constData());
    }
    if (request.repair_geometry) {
        arguments.AddString("-makevalid");
    }
    if (shapefile_set) {
        arguments.AddString("-lco");
        arguments.AddString("ENCODING=UTF-8");
    }

    TranslateOptionsPtr options(
        GDALVectorTranslateOptionsNew(arguments.List(), nullptr));
    if (options == nullptr) {
        return Finish(
            result, BatchJobStatus::kFailed,
            GdalError("Cannot create vector translation options"), timer);
    }
    ProgressContext progress_context{
        &request, &cancellation, &progress, false};

    const QString repair_path = QFileInfo(actual_output).dir().filePath(
        ".vector-repair-"
        + QUuid::createUuid().toString(QUuid::Id128)
        + ".gpkg");
    TemporaryFileGuard repair_guard(repair_path);
    DatasetPtr repaired_source;
    GDALDataset* translation_source = source.get();
    if (request.repair_geometry
        && (request.operation == BatchOperation::kClip
            || request.clip_mode != BatchClipMode::kNone)) {
        CPLStringList repair_arguments;
        repair_arguments.AddString("-f");
        repair_arguments.AddString("GPKG");
        repair_arguments.AddString("-makevalid");
        TranslateOptionsPtr repair_options(
            GDALVectorTranslateOptionsNew(
                repair_arguments.List(), nullptr));
        if (repair_options == nullptr) {
            return Finish(
                result, BatchJobStatus::kFailed,
                GdalError("Cannot create geometry-repair options"), timer);
        }
        GDALVectorTranslateOptionsSetProgress(
            repair_options.get(), TranslateProgress, &progress_context);
        const QByteArray repair_utf8 = repair_path.toUtf8();
        GDALDatasetH repair_source_handles[] = {
            static_cast<GDALDatasetH>(source.get()),
        };
        int repair_usage_error = FALSE;
        DatasetPtr repair_output(static_cast<GDALDataset*>(
            GDALVectorTranslate(
                repair_utf8.constData(), nullptr, 1,
                repair_source_handles, repair_options.get(),
                &repair_usage_error)));
        if (repair_output == nullptr || repair_usage_error != FALSE) {
            if (cancellation.IsCancelled()) {
                return Finish(
                    result, BatchJobStatus::kCancelled, QString(), timer);
            }
            return Finish(
                result, BatchJobStatus::kFailed,
                GdalError("Vector geometry repair failed"), timer);
        }
        repair_output.reset();
        repaired_source.reset(static_cast<GDALDataset*>(GDALOpenEx(
            repair_utf8.constData(),
            GDAL_OF_READONLY | GDAL_OF_VECTOR,
            nullptr, nullptr, nullptr)));
        if (repaired_source == nullptr) {
            return Finish(
                result, BatchJobStatus::kFailed,
                GdalError("Cannot reopen repaired vector dataset"), timer);
        }
        translation_source = repaired_source.get();
    }

    GDALVectorTranslateOptionsSetProgress(
        options.get(), TranslateProgress, &progress_context);
    const QByteArray temporary_utf8 =
        atomic_output.temporary_path().toUtf8();
    GDALDatasetH source_handles[] = {
        static_cast<GDALDatasetH>(translation_source),
    };
    int usage_error = FALSE;
    CPLErrorReset();
    DatasetPtr output(static_cast<GDALDataset*>(GDALVectorTranslate(
        temporary_utf8.constData(),
        nullptr,
        1,
        source_handles,
        options.get(),
        &usage_error)));
    if (output == nullptr || usage_error != FALSE) {
        if (cancellation.IsCancelled()) {
            return Finish(result, BatchJobStatus::kCancelled, QString(), timer);
        }
        return Finish(
            result, BatchJobStatus::kFailed,
            progress_context.callback_failed
                ? "Vector progress callback failed"
                : GdalError("GDAL vector translation failed"),
            timer);
    }
    output.reset();
    options.reset();
    if (cancellation.IsCancelled()) {
        return Finish(result, BatchJobStatus::kCancelled, QString(), timer);
    }

    try {
        Report(request, 92, "Validating vector output", progress);
    } catch (...) {
        return Finish(
            result, BatchJobStatus::kFailed,
            "Vector progress callback failed", timer);
    }
    bool cancelled = false;
    const OperationResult validation = ValidateOutput(
        atomic_output.temporary_path(),
        schema.layer_count,
        expected_crs,
        cancellation,
        &result.processed_count,
        &cancelled);
    if (!validation.ok) {
        return Finish(
            result,
            cancelled ? BatchJobStatus::kCancelled : BatchJobStatus::kFailed,
            cancelled ? QString() : validation.message,
            timer);
    }

    source.reset();
    if (cancellation.IsCancelled()) {
        return Finish(result, BatchJobStatus::kCancelled, QString(), timer);
    }
    const auto paths = DatasetInspector::ValidateBatchPaths({validated_request});
    if (!paths.ok) return Finish(result, BatchJobStatus::kFailed, paths.message, timer);
    const OperationResult commit_result = atomic_output.Commit();
    if (!commit_result.ok) {
        return Finish(
            result, BatchJobStatus::kFailed, commit_result.message, timer);
    }
    try {
        Report(request, 100, "Vector output committed", progress);
    } catch (...) {
        // The durable output is already committed; preserve success.
    }
    return Finish(result, BatchJobStatus::kCompleted, QString(), timer);
}

}  // namespace sampling
