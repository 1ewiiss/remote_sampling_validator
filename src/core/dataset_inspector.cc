#include "dataset_inspector.h"

#include <algorithm>
#include <cmath>
#include <limits>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QStorageInfo>
#include <QTemporaryFile>

#include "atomic_output.h"
#include "gdal_runtime.h"
#include "raster_reader.h"

namespace sampling {
namespace {

constexpr int kMaximumCsvValidationDataRows = 100;
constexpr qint64 kMinimumOutputFreeBytes = 16LL * 1024LL * 1024LL;

const QStringList& LegacyCsvHeader() {
    static const QStringList kHeader = {
        "sample_id", "x", "y", "sampling_method", "classified_label",
        "ground_truth_label", "stratum_id", "cluster_id", "review_status",
        "quality_level", "note",
    };
    return kHeader;
}

const QStringList& QualityScoreCsvHeader() {
    static const QStringList kHeader = []() {
        QStringList header = LegacyCsvHeader();
        header << "quality_score";
        return header;
    }();
    return kHeader;
}

const QStringList& CurrentCsvHeader() {
    static const QStringList kHeader = []() {
        QStringList header = QualityScoreCsvHeader();
        header << "is_very_confident"
               << "is_pure_location"
               << "has_clear_imagery"
               << "has_consistent_evidence"
               << "has_boundary_or_mixed_pixel"
               << "has_severe_issue";
        return header;
    }();
    return kHeader;
}

bool IsSupportedCsvHeader(const QStringList& fields) {
    return fields == LegacyCsvHeader()
           || fields == QualityScoreCsvHeader()
           || fields == CurrentCsvHeader();
}

OperationResult ParseCsvRecord(
    const QByteArray& bytes,
    QStringList* fields) {
    if (fields == nullptr) {
        return OperationResult::Fail("CSV field output is null");
    }

    const QString text = QString::fromUtf8(bytes);
    QStringList parsed_fields;
    QString field;
    bool in_quotes = false;
    bool quote_closed = false;
    for (int index = 0; index < text.size(); ++index) {
        const QChar character = text[index];
        if (in_quotes) {
            if (character == '"') {
                if (index + 1 < text.size() && text[index + 1] == '"') {
                    field += '"';
                    ++index;
                } else {
                    in_quotes = false;
                    quote_closed = true;
                }
            } else {
                field += character;
            }
            continue;
        }

        if (quote_closed && character != ','
            && character != '\r' && character != '\n') {
            return OperationResult::Fail(
                "CSV has characters after a closing quote");
        }
        if (character == '"') {
            if (!field.isEmpty()) {
                return OperationResult::Fail(
                    "CSV has a quote inside an unquoted field");
            }
            in_quotes = true;
        } else if (character == ',') {
            parsed_fields.push_back(field);
            field.clear();
            quote_closed = false;
        } else if (character != '\r' && character != '\n') {
            field += character;
        }
    }
    if (in_quotes) {
        return OperationResult::Fail("CSV has an unterminated quoted field");
    }
    parsed_fields.push_back(field);
    *fields = std::move(parsed_fields);
    return OperationResult::Ok();
}

OperationResult ReadCsvRecord(QFile* file, QByteArray* record, bool* has_value) {
    if (file == nullptr || record == nullptr || has_value == nullptr) {
        return OperationResult::Fail("CSV record output is null");
    }

    QByteArray next_record;
    bool in_quotes = false;
    while (!file->atEnd()) {
        const QByteArray line = file->readLine();
        if (line.isEmpty() && file->error() != QFile::NoError) {
            return OperationResult::Fail(
                "Cannot read CSV: " + file->errorString());
        }
        next_record += line;
        for (int index = 0; index < line.size(); ++index) {
            if (line[index] != '"') {
                continue;
            }
            if (in_quotes && index + 1 < line.size()
                && line[index + 1] == '"') {
                ++index;
            } else {
                in_quotes = !in_quotes;
            }
        }
        if (!in_quotes) {
            *record = std::move(next_record);
            *has_value = true;
            return OperationResult::Ok();
        }
    }
    if (in_quotes) {
        return OperationResult::Fail("CSV has an unterminated quoted field");
    }
    *record = QByteArray();
    *has_value = false;
    return OperationResult::Ok();
}

QString NormalizedAbsolutePath(const QString& path) {
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

#ifdef _WIN32
struct FileIdentity {
    DWORD volume_serial = 0;
    DWORD file_index_high = 0;
    DWORD file_index_low = 0;
};

bool ReadFileIdentity(const QString& path, FileIdentity* identity) {
    if (identity == nullptr) {
        return false;
    }
    // Follow junctions and symbolic links so aliases resolve to the identity
    // of the dataset that a later GDAL open would actually modify.
    HANDLE handle = CreateFileW(
        reinterpret_cast<const wchar_t*>(path.utf16()),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION information = {};
    const bool read = GetFileInformationByHandle(handle, &information) != FALSE;
    CloseHandle(handle);
    if (!read) {
        return false;
    }
    identity->volume_serial = information.dwVolumeSerialNumber;
    identity->file_index_high = information.nFileIndexHigh;
    identity->file_index_low = information.nFileIndexLow;
    return true;
}
#endif

bool SamePath(const QString& left, const QString& right) {
    const QFileInfo left_info(left);
    const QFileInfo right_info(right);
    if (left_info.exists() && right_info.exists()) {
#ifdef _WIN32
        FileIdentity left_identity;
        FileIdentity right_identity;
        if (ReadFileIdentity(left, &left_identity)
            && ReadFileIdentity(right, &right_identity)) {
            return left_identity.volume_serial == right_identity.volume_serial
                   && left_identity.file_index_high
                          == right_identity.file_index_high
                   && left_identity.file_index_low
                          == right_identity.file_index_low;
        }
#else
        const QString canonical_left = left_info.canonicalFilePath();
        const QString canonical_right = right_info.canonicalFilePath();
        if (!canonical_left.isEmpty() && !canonical_right.isEmpty()) {
            return canonical_left == canonical_right;
        }
#endif
    }
    const QString normalized_left =
        NormalizedAbsolutePath(left);
    const QString normalized_right =
        NormalizedAbsolutePath(right);
#ifdef _WIN32
    return normalized_left.compare(
               normalized_right, Qt::CaseInsensitive) == 0;
#else
    return normalized_left == normalized_right;
#endif
}

bool OutputPathIsDirectory(BatchOperation operation) {
    return operation == BatchOperation::kSample
           || operation == BatchOperation::kAccuracyReport;
}

QString ExistingOutputAncestor(
    const QString& output_path,
    bool output_path_is_directory) {
    QString candidate = output_path_is_directory
                            ? QFileInfo(output_path).absoluteFilePath()
                            : QFileInfo(output_path).absolutePath();
    while (!candidate.isEmpty()) {
        const QFileInfo candidate_info(candidate);
        if (candidate_info.exists()) {
            return candidate_info.isDir()
                       ? candidate_info.absoluteFilePath()
                       : QString();
        }
        const QString parent = candidate_info.dir().absolutePath();
        if (parent == candidate) {
            break;
        }
        candidate = parent;
    }
    return QString();
}

bool ExistingFileCanBeReplaced(const QString& path) {
    const QFileInfo info(path);
    if (!info.isFile() || !info.isWritable()) {
        return false;
    }
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(
        reinterpret_cast<const wchar_t*>(path.utf16()));
    if (attributes == INVALID_FILE_ATTRIBUTES
        || (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
        return false;
    }
    // Atomic output commit replaces the directory entry. Requesting DELETE
    // access verifies that operation without opening the file for truncation.
    HANDLE handle = CreateFileW(
        reinterpret_cast<const wchar_t*>(path.utf16()),
        DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(handle);
#endif
    return true;
}

OperationResult ProbeDirectoryWritable(const QString& directory) {
    // A unique create/write/delete cycle checks the effective ACL while
    // leaving both an existing destination and unrelated files untouched.
    QTemporaryFile probe(
        QDir(directory).filePath(".rsv-write-probe-XXXXXX.tmp"));
    probe.setAutoRemove(true);
    if (!probe.open()) {
        return OperationResult::Fail(
            "Output directory cannot create files: " + directory);
    }
    if (probe.write("x", 1) != 1 || !probe.flush()) {
        return OperationResult::Fail(
            "Output directory cannot write files: " + directory);
    }
    probe.close();
    if (!probe.remove()) {
        return OperationResult::Fail(
            "Output writability probe cannot be removed: " + directory);
    }
    return OperationResult::Ok();
}

qint64 SaturatingAdd(qint64 left, qint64 right) {
    const qint64 maximum = std::numeric_limits<qint64>::max();
    if (right > maximum - left) {
        return maximum;
    }
    return left + right;
}

qint64 SaturatingDouble(qint64 value) {
    const qint64 maximum = std::numeric_limits<qint64>::max();
    return value > maximum / 2 ? maximum : value * 2;
}

qint64 InputDatasetSize(const QString& path) {
    const QFileInfo input(path);
    if (input.suffix().compare("shp", Qt::CaseInsensitive) != 0) {
        return std::max<qint64>(0, input.size());
    }

    // Shapefile storage is an extensible set of same-basename files. Counting
    // every regular member avoids understating space for vendor sidecars.
    qint64 total = 0;
    const QFileInfoList files = input.dir().entryInfoList(
        {input.completeBaseName() + ".*"}, QDir::Files);
    for (const QFileInfo& file : files) {
        total = SaturatingAdd(total, std::max<qint64>(0, file.size()));
    }
    return total;
}

OperationResult InspectRaster(const QString& path, DatasetInfo* output) {
    RasterReader reader;
    RasterOpenOptions options;
    options.build_preview = false;
    const OperationResult open_result = reader.Open(path, options);
    if (!open_result.ok) {
        return open_result;
    }

    const RasterInfo& raster = reader.info();
    DatasetInfo next;
    next.type = BatchDatasetType::kRaster;
    next.raster_width = raster.width;
    next.raster_height = raster.height;
    next.band_count = raster.band_count;
    next.extent = {
        raster.extent.min_x,
        raster.extent.min_y,
        raster.extent.max_x,
        raster.extent.max_y,
    };
    next.has_extent = true;
    next.crs = raster.crs_info;
    next.warnings += raster.warnings;

    GDALDriverH driver = GDALIdentifyDriver(
        path.toUtf8().constData(), nullptr);
    next.driver_name = driver == nullptr
                           ? QStringLiteral("Raster")
                           : QString::fromUtf8(
                                 GDALGetDriverShortName(driver));
    *output = std::move(next);
    return OperationResult::Ok();
}

OperationResult InspectVector(const QString& path, DatasetInfo* output) {
    EnsureGdalInitialized();
    GDALDataset* dataset = static_cast<GDALDataset*>(GDALOpenEx(
        path.toUtf8().constData(),
        GDAL_OF_VECTOR | GDAL_OF_READONLY,
        nullptr,
        nullptr,
        nullptr));
    if (dataset == nullptr) {
        return OperationResult::Fail("Cannot open vector file: " + path);
    }

    DatasetInfo next;
    next.type = BatchDatasetType::kVector;
    next.driver_name = QString::fromUtf8(dataset->GetDriverName());
    const int layer_count = dataset->GetLayerCount();
    if (layer_count <= 0) {
        GDALClose(dataset);
        return OperationResult::Fail("Vector dataset has no layers: " + path);
    }

    bool all_feature_counts_known = true;
    qint64 total_feature_count = 0;
    for (int index = 0; index < layer_count; ++index) {
        OGRLayer* layer = dataset->GetLayer(index);
        if (layer == nullptr) {
            GDALClose(dataset);
            return OperationResult::Fail(
                QString("Cannot inspect vector layer %1").arg(index));
        }
        next.layer_names.push_back(QString::fromUtf8(layer->GetName()));
        // FALSE forbids GDAL from scanning the layer during metadata-only
        // preflight. Unknown values remain explicit rather than partial.
        const GIntBig feature_count = layer->GetFeatureCount(FALSE);
        if (feature_count >= 0) {
            const qint64 count = static_cast<qint64>(feature_count);
            if (count > std::numeric_limits<qint64>::max()
                            - total_feature_count) {
                all_feature_counts_known = false;
                next.warnings.push_back(
                    "Vector feature count exceeds the supported range");
            } else {
                total_feature_count += count;
            }
        } else {
            all_feature_counts_known = false;
            next.warnings.push_back(
                QString("Layer %1 does not expose a fast feature count")
                    .arg(next.layer_names.back()));
        }

        OGREnvelope envelope;
        if (layer->GetExtent(&envelope, FALSE) == OGRERR_NONE) {
            if (!next.has_extent) {
                next.extent = {
                    envelope.MinX,
                    envelope.MinY,
                    envelope.MaxX,
                    envelope.MaxY,
                };
                next.has_extent = true;
            } else {
                next.extent.min_x =
                    std::min(next.extent.min_x, envelope.MinX);
                next.extent.min_y =
                    std::min(next.extent.min_y, envelope.MinY);
                next.extent.max_x =
                    std::max(next.extent.max_x, envelope.MaxX);
                next.extent.max_y =
                    std::max(next.extent.max_y, envelope.MaxY);
            }
        } else {
            next.warnings.push_back(
                QString("Layer %1 does not expose a fast extent")
                    .arg(next.layer_names.back()));
        }

        const OGRSpatialReference* spatial_reference = layer->GetSpatialRef();
        if (spatial_reference == nullptr) {
            GDALClose(dataset);
            return OperationResult::Fail(
                QString("Vector layer %1 has no CRS")
                    .arg(next.layer_names.back()));
        }
        char* wkt = nullptr;
        spatial_reference->exportToWkt(&wkt);
        const CrsInfo layer_crs = CrsService::ParseDefinition(
            wkt == nullptr ? QString() : QString::fromUtf8(wkt));
        CPLFree(wkt);
        if (!layer_crs.has_crs || !layer_crs.is_parseable) {
            GDALClose(dataset);
            return OperationResult::Fail(
                QString("Vector layer %1 has an invalid CRS")
                    .arg(next.layer_names.back()));
        }
        if (!next.crs.has_crs) {
            next.crs = layer_crs;
        } else if (next.crs.normalized_wkt != layer_crs.normalized_wkt) {
            next.warnings.push_back(
                "Vector layers use different coordinate systems");
        }
    }

    next.feature_or_row_count = all_feature_counts_known
                                    ? total_feature_count
                                    : -1;

    GDALClose(dataset);
    *output = std::move(next);
    return OperationResult::Ok();
}

OperationResult InspectCsv(
    const QString& path,
    const QString& explicit_crs,
    bool require_explicit_crs,
    DatasetInfo* output) {
    const CrsInfo crs = CrsService::ParseDefinition(explicit_crs);
    if (require_explicit_crs && (!crs.has_crs || !crs.is_parseable)) {
        return OperationResult::Fail(
            "CSV inspection requires a valid explicit CRS");
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return OperationResult::Fail(
            "Cannot open CSV: " + file.errorString());
    }

    QByteArray record;
    bool has_value = false;
    OperationResult read_result = ReadCsvRecord(&file, &record, &has_value);
    if (!read_result.ok || !has_value) {
        return read_result.ok
                   ? OperationResult::Fail("CSV is empty")
                   : read_result;
    }
    if (record.startsWith(QByteArray::fromHex("efbbbf"))) {
        record.remove(0, 3);
    }
    QStringList header;
    OperationResult parse_result = ParseCsvRecord(record, &header);
    if (!parse_result.ok || !IsSupportedCsvHeader(header)) {
        return parse_result.ok
                   ? OperationResult::Fail(
                         "CSV header is not a compatible 11, 12, or 18 column format")
                   : parse_result;
    }

    DatasetInfo next;
    next.type = BatchDatasetType::kCsv;
    next.driver_name = "CSV";
    next.crs = crs;
    QSet<int> sample_ids;
    for (int row = 0; row < kMaximumCsvValidationDataRows; ++row) {
        read_result = ReadCsvRecord(&file, &record, &has_value);
        if (!read_result.ok) {
            return read_result;
        }
        if (!has_value) {
            break;
        }
        QStringList fields;
        parse_result = ParseCsvRecord(record, &fields);
        if (!parse_result.ok) {
            return parse_result;
        }
        if (fields.size() != header.size()) {
            return OperationResult::Fail(
                QString("CSV record %1 has %2 fields; expected %3")
                    .arg(row + 2)
                    .arg(fields.size())
                    .arg(header.size()));
        }
        bool id_ok = false;
        const int sample_id = fields[0].toInt(&id_ok);
        bool x_ok = false;
        bool y_ok = false;
        const double x = fields[1].toDouble(&x_ok);
        const double y = fields[2].toDouble(&y_ok);
        if (!id_ok || sample_id <= 0 || sample_ids.contains(sample_id)) {
            return OperationResult::Fail(
                QString("CSV record %1 has an invalid or duplicate sample_id")
                    .arg(row + 2));
        }
        if (!x_ok || !y_ok || !std::isfinite(x) || !std::isfinite(y)) {
            return OperationResult::Fail(
                QString("CSV record %1 has an invalid coordinate")
                    .arg(row + 2));
        }
        sample_ids.insert(sample_id);
        if (!next.has_extent) {
            next.extent = {x, y, x, y};
            next.has_extent = true;
        } else {
            next.extent.min_x = std::min(next.extent.min_x, x);
            next.extent.min_y = std::min(next.extent.min_y, y);
            next.extent.max_x = std::max(next.extent.max_x, x);
            next.extent.max_y = std::max(next.extent.max_y, y);
        }
        ++next.feature_or_row_count;
    }
    if (!file.atEnd()) {
        next.feature_or_row_count = -1;
        next.warnings.push_back(
            QString("CSV row count is unknown because validation was limited "
                    "to the first %1 data rows")
                .arg(kMaximumCsvValidationDataRows));
    }
    *output = std::move(next);
    return OperationResult::Ok();
}

OperationResult InspectDataset(
    const QString& path,
    const QString& explicit_csv_crs,
    bool require_explicit_csv_crs,
    DatasetInfo* output) {
    const QFileInfo file_info(path);
    if (!file_info.exists() || !file_info.isFile()
        || !file_info.isReadable()) {
        return OperationResult::Fail(
            "Dataset is not a readable file: " + path);
    }

    DatasetInfo next;
    OperationResult result;
    if (file_info.suffix().compare("csv", Qt::CaseInsensitive) == 0) {
        result = InspectCsv(
            path, explicit_csv_crs, require_explicit_csv_crs, &next);
    } else {
        EnsureGdalInitialized();
        GDALDataset* dataset = static_cast<GDALDataset*>(GDALOpenEx(
            path.toUtf8().constData(),
            GDAL_OF_READONLY | GDAL_OF_RASTER | GDAL_OF_VECTOR,
            nullptr,
            nullptr,
            nullptr));
        if (dataset == nullptr) {
            return OperationResult::Fail(
                "Cannot open supported dataset: " + path);
        }
        const int raster_band_count = dataset->GetRasterCount();
        const int vector_layer_count = dataset->GetLayerCount();
        GDALClose(dataset);

          if (vector_layer_count > 0) {
              result = InspectVector(path, &next);
          } else if (raster_band_count > 0) {
              result = InspectRaster(path, &next);
          } else {
              result = InspectRaster(path, &next);
          }
    }
    if (!result.ok) {
        return result;
    }
    *output = std::move(next);
    return OperationResult::Ok();
}

// Existing hard links share an identity even if their absolute paths differ.
QString PathKey(const QString& path) {
    const QFileInfo info(path);
#ifdef _WIN32
    FileIdentity identity;
    if (info.exists() && ReadFileIdentity(info.absoluteFilePath(), &identity)) {
        return QStringLiteral("id:%1:%2:%3").arg(identity.volume_serial)
            .arg(identity.file_index_high).arg(identity.file_index_low);
    }
#endif
    QString key = info.canonicalFilePath();
    if (key.isEmpty()) {
        const auto parent = info.absoluteDir().canonicalPath();
        key = parent.isEmpty() ? NormalizedAbsolutePath(path) : QDir(parent).filePath(info.fileName());
    }
#ifdef _WIN32
    key = key.toCaseFolded();
#endif
    return key;
}

QStringList DatasetPaths(const QString& path) {
    return QFileInfo(path).suffix().compare("shp", Qt::CaseInsensitive) == 0
               ? ShapefilePaths(path) : QStringList{QFileInfo(path).absoluteFilePath()};
}

}  // namespace

OperationResult DatasetInspector::ValidateBatchPaths(
    const QVector<BatchJobRequest>& requests, QStringList* existing,
    const QStringList& other_inputs) {
    if (existing) existing->clear();
    QSet<QString> inputs;
    const auto protect = [&](const QString& path) {
        if (!path.isEmpty()) {
            for (const auto& file : DatasetPaths(path)) inputs.insert(PathKey(file));
        }
    };
    for (const auto& path : other_inputs) protect(path);
    for (const auto& raw : requests) {
        const auto request = EffectiveBatchRequest(raw);
        protect(request.input_path);
        protect(request.study_area_path);
        if (request.operation != BatchOperation::kSample) continue;
        const auto& parameters = request.sampling_parameters;
        if (request.sampling_method == SamplingMethod::kCluster) {
            protect(parameters.cluster_layer_path);
        } else if (request.sampling_method == SamplingMethod::kStratified &&
                   parameters.stratification_source == StratificationSource::kExternalLayer) {
            protect(parameters.stratification_layer_path);
        }
    }

    QSet<QString> outputs;
    for (const auto& request : requests) {
        if (request.operation == BatchOperation::kImport || request.output_path.isEmpty()) continue;
        QString target = request.output_path;
        if (OutputPathIsDirectory(request.operation)) {
            // The runner sends one ROI or one CSV to each producer.
            const bool sample = request.operation == BatchOperation::kSample;
            target = BatchCsvPath(request.operation, target,
                                  sample ? request.study_area_path : request.input_path, 1);
        }
        for (const auto& file : DatasetPaths(target)) {
            const auto key = PathKey(file);
            const auto display = QDir::toNativeSeparators(file);
            if (inputs.contains(key)) {
                return OperationResult::Fail(QStringLiteral(
                    "输出与输入或研究区冲突，请更换输出位置：%1").arg(display));
            }
            if (outputs.contains(key)) {
                return OperationResult::Fail(QStringLiteral(
                    "多个批处理任务使用了相同的输出路径：%1").arg(display));
            }
            outputs.insert(key);
            const QFileInfo info(file);
            if (info.isSymLink() || (info.exists() && !info.isFile())) {
                return OperationResult::Fail(QStringLiteral("输出目标不是普通文件：%1").arg(display));
            }
            if (!info.exists()) continue;
            if (existing) {
                existing->append(file);
            } else if (!request.approved_outputs.contains(file)) {
                return OperationResult::Fail(QStringLiteral(
                    "输出文件已存在且未确认覆盖，请重新检查：%1").arg(display));
            }
        }
    }
    return OperationResult::Ok();
}

OperationResult DatasetInspector::Inspect(
    const QString& path,
    const QString& explicit_csv_crs,
    DatasetInfo* output) {
    if (output == nullptr) {
        return OperationResult::Fail("Dataset metadata output is null");
    }
    return InspectDataset(path, explicit_csv_crs, true, output);
}

OperationResult DatasetInspector::ValidateRequest(
    const BatchJobRequest& raw_request,
    QStringList* warnings) {
    const auto request = EffectiveBatchRequest(raw_request);
    QStringList next_warnings;
    DatasetInfo input_info;
    const bool requires_csv_crs =
        request.operation != BatchOperation::kAccuracyReport;
    const OperationResult inspect_result = InspectDataset(
        request.input_path,
        request.source_crs,
        requires_csv_crs,
        &input_info);
    if (!inspect_result.ok) {
        return inspect_result;
    }
    if (input_info.type != request.dataset_type) {
        return OperationResult::Fail(
            "The input dataset type does not match the batch request");
    }
    next_warnings += input_info.warnings;

    const bool requires_output =
        request.operation != BatchOperation::kImport;
    if (requires_output && request.output_path.trimmed().isEmpty()) {
        return OperationResult::Fail("Batch output path is empty");
    }
    if (!request.output_path.trimmed().isEmpty()) {
        if (SamePath(request.input_path, request.output_path)) {
            return OperationResult::Fail(
                "Input and output paths must be different");
        }
        const bool output_path_is_directory =
            OutputPathIsDirectory(request.operation);
        const QFileInfo output_info(request.output_path);
        QString probe_directory;
        if (output_path_is_directory) {
            if (output_info.exists() && !output_info.isDir()) {
                return OperationResult::Fail(
                    "Directory output path is not a directory: "
                    + output_info.absoluteFilePath());
            }
            probe_directory = output_info.exists()
                                  ? output_info.absoluteFilePath()
                                  : ExistingOutputAncestor(
                                        request.output_path, true);
        } else {
            if (output_info.exists() && !output_info.isFile()) {
                return OperationResult::Fail(
                    "File output path is not a file: "
                    + output_info.absoluteFilePath());
            }
            if (output_info.exists()
                && !ExistingFileCanBeReplaced(
                    output_info.absoluteFilePath())) {
                return OperationResult::Fail(
                    "Existing output file cannot be replaced: "
                    + output_info.absoluteFilePath());
            }
            const QFileInfo parent_info(output_info.absolutePath());
            if (!parent_info.exists() || !parent_info.isDir()) {
                return OperationResult::Fail(
                    "Output directory does not exist: "
                    + output_info.absolutePath());
            }
            probe_directory = parent_info.absoluteFilePath();
        }
        if (probe_directory.isEmpty()) {
            return OperationResult::Fail(
                "Output directory is not writable: "
                + output_info.absolutePath());
        }
        const OperationResult probe_result =
            ProbeDirectoryWritable(probe_directory);
        if (!probe_result.ok) {
            return probe_result;
        }

        const QStorageInfo storage(probe_directory);
        if (!storage.isValid() || !storage.isReady()) {
            return OperationResult::Fail(
                "Cannot determine output storage availability");
        }
        const qint64 estimated_bytes = std::max(
            kMinimumOutputFreeBytes,
            SaturatingDouble(InputDatasetSize(request.input_path)));
        if (storage.bytesAvailable() < estimated_bytes) {
            return OperationResult::Fail(
                QString("Output storage has %1 bytes available; %2 bytes are required")
                    .arg(storage.bytesAvailable())
                    .arg(estimated_bytes));
        }
    }

    const bool requires_study_area =
        request.operation == BatchOperation::kClip
        || request.clip_mode != BatchClipMode::kNone;
    if (requires_study_area) {
        const QFileInfo study_area(request.study_area_path);
        if (!study_area.exists() || !study_area.isFile()
            || !study_area.isReadable()) {
            return OperationResult::Fail(
                "A readable study-area dataset is required");
        }
        if (SamePath(request.study_area_path, request.output_path)) {
            return OperationResult::Fail(
                "Study-area and output paths must be different");
        }
        DatasetInfo study_area_info;
        const OperationResult study_area_result = InspectVector(
            request.study_area_path, &study_area_info);
        if (!study_area_result.ok) {
            return OperationResult::Fail(
                "Study-area dataset is invalid: "
                + study_area_result.message);
        }
        next_warnings += study_area_info.warnings;
    }

    if (request.dataset_type == BatchDatasetType::kRaster &&
        request.raster_content == RasterContentType::kClassification &&
        request.resampling != RasterResampling::kNearest) {
        return OperationResult::Fail(QStringLiteral("分类栅格必须使用最近邻重采样。"));
    }
    if (!request.target_crs.trimmed().isEmpty()) {
        const CrsInfo target =
            CrsService::ParseDefinition(request.target_crs);
        if (!target.has_crs || !target.is_parseable) {
            return OperationResult::Fail("Target CRS is invalid");
        }
    }
    if (request.operation == BatchOperation::kReproject
        && request.target_crs.trimmed().isEmpty()) {
        return OperationResult::Fail(
            "Reprojection requires a target CRS");
    }

    if (warnings != nullptr) {
        *warnings = std::move(next_warnings);
    }
    return OperationResult::Ok();
}

}  // namespace sampling
