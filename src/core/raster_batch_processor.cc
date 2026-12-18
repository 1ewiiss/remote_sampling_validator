#include "raster_batch_processor.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

#include <cpl_error.h>
#include <cpl_string.h>
#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogr_spatialref.h>

#include <QElapsedTimer>
#include <QFileInfo>
#include <QStringList>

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

struct WarpOptionsCloser {
    void operator()(GDALWarpAppOptions* options) const {
        if (options != nullptr) {
            GDALWarpAppOptionsFree(options);
        }
    }
};

using DatasetPtr = std::unique_ptr<GDALDataset, DatasetCloser>;
using WarpOptionsPtr =
    std::unique_ptr<GDALWarpAppOptions, WarpOptionsCloser>;

QString GdalError(const QString& fallback) {
    const char* message = CPLGetLastErrorMsg();
    if (message == nullptr || *message == '\0') {
        return fallback;
    }
    return fallback + ": " + QString::fromUtf8(message);
}

BatchJobResult BaseResult(const BatchJobRequest& request) {
    BatchJobResult result;
    result.job_id = request.id;
    result.status = BatchJobStatus::kRunning;
    result.input_path = request.input_path;
    result.output_path = request.output_path;
    return result;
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

QString ResamplingName(RasterResampling resampling) {
    switch (resampling) {
        case RasterResampling::kNearest:
            return "near";
        case RasterResampling::kBilinear:
            return "bilinear";
        case RasterResampling::kCubic:
            return "cubic";
    }
    return QString();
}

QString NoDataArgument(GDALDataset* dataset) {
    QStringList values;
    for (int band_index = 1;
         band_index <= dataset->GetRasterCount();
         ++band_index) {
        int has_no_data = FALSE;
        const double value = dataset->GetRasterBand(band_index)->GetNoDataValue(
            &has_no_data);
        if (has_no_data == FALSE) {
            return QString();
        }
        if (std::isnan(value)) {
            values.push_back("nan");
        } else if (std::isfinite(value)) {
            values.push_back(QString::number(value, 'g', 17));
        } else {
            return QString();
        }
    }
    return values.join(' ');
}

OperationResult ValidateSpatialReference(
    const char* output_wkt,
    const QString& expected_definition) {
    if (output_wkt == nullptr || *output_wkt == '\0') {
        return OperationResult::Fail("Raster output has no CRS");
    }
    OGRSpatialReference output_reference;
    output_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    if (output_reference.SetFromUserInput(output_wkt) != OGRERR_NONE) {
        return OperationResult::Fail("Raster output CRS is invalid");
    }

    OGRSpatialReference expected_reference;
    expected_reference.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    if (expected_reference.SetFromUserInput(
            expected_definition.toUtf8().constData())
        != OGRERR_NONE) {
        return OperationResult::Fail("Expected raster CRS is invalid");
    }
    if (output_reference.IsSame(&expected_reference) == FALSE) {
        return OperationResult::Fail(
            "Raster output CRS does not match the requested CRS");
    }
    return OperationResult::Ok();
}

OperationResult ValidateOutput(
    const QString& path,
    GDALDataset* source,
    const QString& expected_crs,
    qint64* processed_count) {
    const QByteArray path_utf8 = QFileInfo(path).absoluteFilePath().toUtf8();
    DatasetPtr output(static_cast<GDALDataset*>(GDALOpenEx(
        path_utf8.constData(),
        GDAL_OF_READONLY | GDAL_OF_RASTER,
        nullptr,
        nullptr,
        nullptr)));
    if (output == nullptr) {
        return OperationResult::Fail(
            GdalError("Cannot reopen temporary raster output"));
    }

    const char* driver_name = output->GetDriver() == nullptr
                                  ? nullptr
                                  : output->GetDriver()->GetDescription();
    if (driver_name == nullptr || QByteArray(driver_name) != "GTiff") {
        return OperationResult::Fail("Raster output driver is not GTiff");
    }
    const int width = output->GetRasterXSize();
    const int height = output->GetRasterYSize();
    if (width <= 0 || height <= 0
        || output->GetRasterCount() != source->GetRasterCount()) {
        return OperationResult::Fail(
            "Raster output dimensions or band count are invalid");
    }

    double transform[6] = {};
    if (output->GetGeoTransform(transform) != CE_None) {
        return OperationResult::Fail("Raster output has no geotransform");
    }
    for (const double coefficient : transform) {
        if (!std::isfinite(coefficient)) {
            return OperationResult::Fail(
                "Raster output geotransform is not finite");
        }
    }
    const double determinant =
        transform[1] * transform[5] - transform[2] * transform[4];
    if (!std::isfinite(determinant)
        || std::abs(determinant) <= std::numeric_limits<double>::epsilon()) {
        return OperationResult::Fail(
            "Raster output geotransform is singular");
    }

    const OperationResult crs_result = ValidateSpatialReference(
        output->GetProjectionRef(), expected_crs);
    if (!crs_result.ok) {
        return crs_result;
    }

    for (int band_index = 1;
         band_index <= output->GetRasterCount();
         ++band_index) {
        GDALRasterBand* source_band = source->GetRasterBand(band_index);
        GDALRasterBand* output_band = output->GetRasterBand(band_index);
        if (source_band == nullptr || output_band == nullptr
            || output_band->GetRasterDataType() == GDT_Unknown) {
            return OperationResult::Fail("Raster output band is invalid");
        }

        int source_has_no_data = FALSE;
        int output_has_no_data = FALSE;
        const double source_no_data =
            source_band->GetNoDataValue(&source_has_no_data);
        const double output_no_data =
            output_band->GetNoDataValue(&output_has_no_data);
        const bool matching_no_data =
            output_has_no_data != FALSE
            && ((std::isnan(source_no_data) && std::isnan(output_no_data))
                || (std::isfinite(source_no_data)
                    && std::isfinite(output_no_data)
                    && std::abs(source_no_data - output_no_data)
                           <= std::max(1.0, std::abs(source_no_data)) * 1e-12));
        if (source_has_no_data != FALSE && !matching_no_data) {
            return OperationResult::Fail(
                "Raster output did not preserve NoData");
        }

        double value = 0.0;
        if (output_band->RasterIO(
                GF_Read,
                0,
                0,
                1,
                1,
                &value,
                1,
                1,
                GDT_Float64,
                0,
                0,
                nullptr)
            != CE_None) {
            return OperationResult::Fail("Raster output band is unreadable");
        }
    }

    if (processed_count != nullptr) {
        *processed_count = static_cast<qint64>(width)
                           * static_cast<qint64>(height)
                           * static_cast<qint64>(output->GetRasterCount());
    }
    return OperationResult::Ok();
}

struct ProgressContext {
    const BatchJobRequest* request = nullptr;
    const BatchCancellationToken* cancellation = nullptr;
    const std::function<void(const BatchProgress&)>* progress = nullptr;
    bool callback_failed = false;
};

int WarpProgress(double complete, const char*, void* user_data) {
    ProgressContext* context = static_cast<ProgressContext*>(user_data);
    if (context == nullptr || context->request == nullptr
        || context->cancellation == nullptr) {
        return FALSE;
    }
    try {
        Report(
            *context->request,
            static_cast<int>(std::lround(complete * 95.0)),
            QStringLiteral("Warping raster"),
            *context->progress);
    } catch (...) {
        context->callback_failed = true;
        return FALSE;
    }
    return context->cancellation->IsCancelled() ? FALSE : TRUE;
}

// Represent validity as alpha during Warp, then store it as an internal
// GeoTIFF mask. Both VRTs are lazy and keep the original band count on disk.
DatasetPtr TranslateMask(GDALDataset* source, int bands, const char* destination,
                         ProgressContext* progress) {
    const bool to_tiff = destination[0] != 0;
    CPLStringList args;
    args.AddString("-of").AddString(to_tiff ? "GTiff" : "VRT");
    for (int i = 1; i <= bands; ++i) {
        args.AddString("-b").AddString(QByteArray::number(i).constData());
    }
    if (to_tiff) {
        args.AddString("-mask").AddString(QByteArray::number(bands + 1).constData());
        args.AddString("-co").AddString("TILED=YES");
        args.AddString("-co").AddString("BIGTIFF=IF_SAFER");
    } else {
        args.AddString("-mask").AddString("none");
        args.AddString("-b").AddString("mask");
    }
    std::unique_ptr<GDALTranslateOptions, decltype(&GDALTranslateOptionsFree)> options(
        GDALTranslateOptionsNew(args.List(), nullptr), GDALTranslateOptionsFree);
    if (!options) return {};
    if (progress) GDALTranslateOptionsSetProgress(options.get(), WarpProgress, progress);
    int usage_error = FALSE;
    DatasetPtr output(static_cast<GDALDataset*>(
        GDALTranslate(destination, source, options.get(), &usage_error)));
    if (usage_error) return {};
    return output;
}

}  // namespace

BatchJobResult RasterBatchProcessor::Run(
    const BatchJobRequest& raw_request,
    const BatchCancellationToken& cancellation,
    const std::function<void(const BatchProgress&)>& progress) {
    const auto request = EffectiveBatchRequest(raw_request);
    QElapsedTimer timer;
    timer.start();
    BatchJobResult result = BaseResult(request);

    if (cancellation.IsCancelled()) {
        return Finish(
            result, BatchJobStatus::kCancelled, QString(), timer);
    }
    if (request.dataset_type != BatchDatasetType::kRaster) {
        return Finish(
            result,
            BatchJobStatus::kFailed,
            "Raster processor requires a raster request",
            timer);
    }
    if (request.operation != BatchOperation::kClip
        && request.operation != BatchOperation::kReproject
        && request.operation != BatchOperation::kProcess) {
        return Finish(
            result,
            BatchJobStatus::kFailed,
            "Raster processor does not support this operation",
            timer);
    }
    if (request.raster_content == RasterContentType::kClassification
        && request.resampling != RasterResampling::kNearest) {
        return Finish(
            result,
            BatchJobStatus::kFailed,
            "Classification rasters require nearest-neighbor resampling",
            timer);
    }
    const QString resampling = ResamplingName(request.resampling);
    if (resampling.isEmpty()) {
        return Finish(
            result,
            BatchJobStatus::kFailed,
            "Raster resampling method is invalid",
            timer);
    }

    try {
        Report(request, 0, "Validating raster request", progress);
    } catch (...) {
        return Finish(
            result,
            BatchJobStatus::kFailed,
            "Raster progress callback failed",
            timer);
    }
    if (cancellation.IsCancelled()) {
        return Finish(
            result, BatchJobStatus::kCancelled, QString(), timer);
    }

    const OperationResult preflight =
        DatasetInspector::ValidateRequest(request, &result.warnings);
    if (!preflight.ok) {
        return Finish(
            result, BatchJobStatus::kFailed, preflight.message, timer);
    }

    EnsureGdalInitialized();
    CPLErrorReset();
    const QByteArray input_utf8 =
        QFileInfo(request.input_path).absoluteFilePath().toUtf8();
    DatasetPtr source(static_cast<GDALDataset*>(GDALOpenEx(
        input_utf8.constData(),
        GDAL_OF_READONLY | GDAL_OF_RASTER,
        nullptr,
        nullptr,
        nullptr)));
    if (source == nullptr || source->GetRasterCount() <= 0) {
        return Finish(
            result,
            BatchJobStatus::kFailed,
            GdalError("Cannot open source raster"),
            timer);
    }

    const QString source_crs = QString::fromUtf8(source->GetProjectionRef());
    const QString expected_crs = request.target_crs.trimmed().isEmpty()
                                     ? source_crs : request.target_crs;
    if (source_crs.trimmed().isEmpty()) {
        return Finish(
            result,
            BatchJobStatus::kFailed,
            "Source raster has no CRS",
            timer);
    }

    // Warp always targets a sibling temporary path. Validation and cancellation
    // therefore happen before the user's existing raster is replaced.
    AtomicOutput atomic_output;
    const OperationResult atomic_result =
        AtomicOutput::Create(request.output_path, false, &atomic_output);
    if (!atomic_result.ok) {
        return Finish(
            result, BatchJobStatus::kFailed, atomic_result.message, timer);
    }

    // Keep GDAL's internal worker count at one: BatchJobRunner already provides
    // bounded outer concurrency and nested pools would oversubscribe memory/CPU.
    const int bands = source->GetRasterCount();
    const int flags = source->GetRasterBand(1)->GetMaskFlags();
    const bool explicit_mask = (flags & (GMF_ALL_VALID | GMF_ALPHA | GMF_NODATA)) == 0;
    if (QFileInfo::exists(request.output_path + ".msk")) {
        return Finish(result, BatchJobStatus::kFailed,
                      QStringLiteral("输出路径存在同名外部掩膜，请更换输出位置。"), timer);
    }
    for (int i = 1; i <= bands; ++i) {
        if (bands > 1 && source->GetRasterBand(i)->GetMaskFlags() == 0) {
            return Finish(result, BatchJobStatus::kFailed,
                          QStringLiteral("不同波段的独立掩膜不能安全合并为共享掩膜。"), timer);
        }
    }
    const QString no_data = NoDataArgument(source.get());
    const bool write_mask = explicit_mask || (no_data.isEmpty() && !(flags & GMF_ALPHA));
    DatasetPtr masked_source;
    if (explicit_mask) {
        masked_source = TranslateMask(source.get(), bands, "", nullptr);
        if (!masked_source) {
            return Finish(result, BatchJobStatus::kFailed, GdalError("Cannot read raster mask"), timer);
        }
    }
    CPLStringList arguments;
    arguments.AddString("-of").AddString(write_mask ? "VRT" : "GTiff");
    if (explicit_mask) arguments.AddString("-srcalpha");
    if (write_mask) {
        arguments.AddString("-dstalpha");
        arguments.AddString("-wo").AddString("DST_ALPHA_MAX=255");
    }
    arguments.AddString("-r");
    const QByteArray resampling_utf8 = resampling.toUtf8();
    arguments.AddString(resampling_utf8.constData());
    arguments.AddString("-wm");
    arguments.AddString("64");
    arguments.AddString("-wo");
    arguments.AddString("NUM_THREADS=1");
    if (!write_mask) {
        arguments.AddString("-co").AddString("TILED=YES");
        arguments.AddString("-co").AddString("BIGTIFF=IF_SAFER");
    }

    QByteArray target_crs_utf8;
    if (!request.target_crs.trimmed().isEmpty()) {
        arguments.AddString("-t_srs");
        target_crs_utf8 = request.target_crs.toUtf8();
        arguments.AddString(target_crs_utf8.constData());
    }
    QByteArray cutline_utf8;
    if (request.operation == BatchOperation::kClip
        || request.clip_mode != BatchClipMode::kNone) {
        arguments.AddString("-cutline");
        cutline_utf8 = QFileInfo(request.study_area_path)
                           .absoluteFilePath()
                           .toUtf8();
        arguments.AddString(cutline_utf8.constData());
        arguments.AddString("-crop_to_cutline");
    }

    QByteArray no_data_utf8;
    if (!no_data.isEmpty()) {
        no_data_utf8 = no_data.toUtf8();
        arguments.AddString("-srcnodata");
        arguments.AddString(no_data_utf8.constData());
        arguments.AddString("-dstnodata");
        arguments.AddString(no_data_utf8.constData());
    }

    WarpOptionsPtr options(GDALWarpAppOptionsNew(arguments.List(), nullptr));
    if (options == nullptr) {
        return Finish(
            result,
            BatchJobStatus::kFailed,
            GdalError("Cannot create GDAL Warp options"),
            timer);
    }
    ProgressContext progress_context{
        &request, &cancellation, &progress, false};
    GDALWarpAppOptionsSetProgress(
        options.get(), WarpProgress, &progress_context);

    const QByteArray temporary_utf8 =
        atomic_output.temporary_path().toUtf8();
    GDALDatasetH source_handles[] = {
        static_cast<GDALDatasetH>(masked_source ? masked_source.get() : source.get()),
    };
    int usage_error = FALSE;
    CPLErrorReset();
    DatasetPtr output(static_cast<GDALDataset*>(GDALWarp(
        write_mask ? "" : temporary_utf8.constData(),
        nullptr,
        1,
        source_handles,
        options.get(),
        &usage_error)));
    if (output == nullptr || usage_error != FALSE) {
        if (cancellation.IsCancelled()) {
            return Finish(
                result, BatchJobStatus::kCancelled, QString(), timer);
        }
        const QString error = progress_context.callback_failed
                                  ? "Raster progress callback failed"
                                  : GdalError("GDAL raster Warp failed");
        return Finish(result, BatchJobStatus::kFailed, error, timer);
    }
    if (write_mask) {
        auto tiff = TranslateMask(output.get(), bands, temporary_utf8.constData(), &progress_context);
        if (!tiff || tiff->GetRasterBand(1)->GetMaskFlags() != GMF_PER_DATASET ||
            QFileInfo::exists(atomic_output.temporary_path() + ".msk")) {
            return Finish(result, cancellation.IsCancelled() ? BatchJobStatus::kCancelled
                                                             : BatchJobStatus::kFailed,
                          QStringLiteral("无法安全写入内部掩膜，请检查输出目录和同名外部掩膜。"), timer);
        }
    }
    output.reset();
    options.reset();

    if (cancellation.IsCancelled()) {
        return Finish(
            result, BatchJobStatus::kCancelled, QString(), timer);
    }
    try {
        Report(request, 96, "Validating raster output", progress);
    } catch (...) {
        return Finish(
            result,
            BatchJobStatus::kFailed,
            "Raster progress callback failed",
            timer);
    }
    const OperationResult validation = ValidateOutput(
        atomic_output.temporary_path(),
        source.get(),
        expected_crs,
        &result.processed_count);
    if (!validation.ok) {
        return Finish(
            result, BatchJobStatus::kFailed, validation.message, timer);
    }
    if (cancellation.IsCancelled()) {
        return Finish(
            result, BatchJobStatus::kCancelled, QString(), timer);
    }

    const auto paths = DatasetInspector::ValidateBatchPaths({request});
    if (!paths.ok) return Finish(result, BatchJobStatus::kFailed, paths.message, timer);
    const OperationResult commit_result = atomic_output.Commit();
    if (!commit_result.ok) {
        return Finish(
            result, BatchJobStatus::kFailed, commit_result.message, timer);
    }
    try {
        Report(request, 100, "Raster output committed", progress);
    } catch (...) {
        // The durable output is already committed; preserve the successful job.
    }
    return Finish(
        result, BatchJobStatus::kCompleted, QString(), timer);
}

}  // namespace sampling
