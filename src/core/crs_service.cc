#include "crs_service.h"

#include <cpl_conv.h>
#include <cpl_error.h>
#include <cpl_string.h>
#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>
#include <QUuid>
#include <QVector>

#include "gdal_runtime.h"

namespace sampling {
    namespace {

        using SpatialReferencePtr =
            std::unique_ptr<OGRSpatialReference>;

        using CoordinateTransformationPtr =
            std::unique_ptr<
            OGRCoordinateTransformation,
            void (*)(OGRCoordinateTransformation*)>;

        QString Utf8OrEmpty(const char* text) {
            return text == nullptr
                ? QString()
                : QString::fromUtf8(text);
        }

        QString AxisOrientationToString(
            OGRAxisOrientation orientation) {
            switch (orientation) {
            case OAO_North:
                return QStringLiteral("north");
            case OAO_South:
                return QStringLiteral("south");
            case OAO_East:
                return QStringLiteral("east");
            case OAO_West:
                return QStringLiteral("west");
            case OAO_Up:
                return QStringLiteral("up");
            case OAO_Down:
                return QStringLiteral("down");
            case OAO_Other:
            default:
                return QStringLiteral("other");
            }
        }

        SpatialReferencePtr ParseSpatialReference(
            QString definition,
            QString* error_message) {
            definition = definition.trimmed();

            if (definition.isEmpty()) {
                if (error_message != nullptr) {
                    *error_message = QStringLiteral("坐标参考系为空。");
                }
                return nullptr;
            }

            static const QRegularExpression kEpsgNumber(
                QStringLiteral("^\\d+$"));

            if (kEpsgNumber.match(definition).hasMatch()) {
                definition.prepend(QStringLiteral("EPSG:"));
            }

            auto spatial_reference =
                std::make_unique<OGRSpatialReference>();

            QByteArray definition_utf8 = definition.toUtf8();

            OGRErr parse_result =
                spatial_reference->SetFromUserInput(
                    definition_utf8.constData());

            if (parse_result != OGRERR_NONE) {
                // ArcGIS .prj / ESRI WKT 的明确回退路径。
                spatial_reference =
                    std::make_unique<OGRSpatialReference>();

                char* esri_lines[] = {
                    definition_utf8.data(),
                    nullptr,
                };

                parse_result =
                    spatial_reference->importFromESRI(
                        esri_lines);
            }

            if (parse_result != OGRERR_NONE ||
                spatial_reference->Validate() != OGRERR_NONE) {
                if (error_message != nullptr) {
                    *error_message =
                        QStringLiteral(
                            "OGR 无法解析该 CRS。请提供有效的 EPSG 编号、"
                            "WKT1/WKT2 或完整 ArcGIS .prj 内容。");
                }
                return nullptr;
            }

            spatial_reference->SetAxisMappingStrategy(
                OAMS_TRADITIONAL_GIS_ORDER);

            return spatial_reference;
        }

        QString ExportNormalizedWkt(
            const OGRSpatialReference& spatial_reference) {
            const char* const options[] = {
                "FORMAT=WKT2_2019",
                "MULTILINE=NO",
                nullptr,
            };

            char* wkt = nullptr;

            if (spatial_reference.exportToWkt(
                &wkt,
                options) != OGRERR_NONE ||
                wkt == nullptr) {
                return QString();
            }

            const QString result =
                QString::fromUtf8(wkt);

            CPLFree(wkt);
            return result;
        }

        QString ReadAxisOrder(
            const OGRSpatialReference& spatial_reference) {
            QStringList axes;

            const int axis_count =
                spatial_reference.GetAxesCount();

            for (int index = 0;
                index < axis_count;
                ++index) {
                OGRAxisOrientation orientation =
                    OAO_Other;

                const char* axis_name =
                    spatial_reference.GetAxis(
                        nullptr,
                        index,
                        &orientation);

                axes.append(
                    QStringLiteral("%1[%2]")
                    .arg(
                        Utf8OrEmpty(axis_name),
                        AxisOrientationToString(
                            orientation)));
            }

            const QString native_axes =
                axes.isEmpty()
                ? QStringLiteral("未声明")
                : axes.join(QStringLiteral(", "));

            return QStringLiteral(
                "原生轴：%1；应用轴：X/Y "
                "(OAMS_TRADITIONAL_GIS_ORDER)")
                .arg(native_axes);
        }

        CoordinateTransformationPtr
            CreateStrictTransformation(
                const OGRSpatialReference& source,
                const OGRSpatialReference& target) {
            OGRCoordinateTransformationOptions options;

            // 禁止 PROJ 静默使用低精度 ballpark 转换。
            options.SetBallparkAllowed(false);
            options.SetOnlyBest(true);

            return CoordinateTransformationPtr(
                OGRCreateCoordinateTransformation(
                    &source,
                    &target,
                    options),
                OGRCoordinateTransformation::DestroyCT);
        }

        QString ReadDatum(
            const OGRSpatialReference& spatial_reference) {
            const char* datum =
                spatial_reference.GetAttrValue("DATUM");

            if (datum == nullptr) {
                datum =
                    spatial_reference.GetAttrValue(
                        "GEODETICDATUM");
            }

            return Utf8OrEmpty(datum);
        }

        QString ReadEllipsoid(
            const OGRSpatialReference& spatial_reference) {
            const char* ellipsoid =
                spatial_reference.GetAttrValue(
                    "ELLIPSOID");

            if (ellipsoid == nullptr) {
                ellipsoid =
                    spatial_reference.GetAttrValue(
                        "SPHEROID");
            }

            return Utf8OrEmpty(ellipsoid);
        }
        struct GdalDatasetDeleter {
            void operator()(GDALDataset* dataset) const {
                if (dataset != nullptr) {
                    GDALClose(dataset);
                }
            }
        };

        struct VectorTranslateOptionsDeleter {
            void operator()(
                GDALVectorTranslateOptions* options) const {
                if (options != nullptr) {
                    GDALVectorTranslateOptionsFree(options);
                }
            }
        };

        struct WarpOptionsDeleter {
            void operator()(
                GDALWarpAppOptions* options) const {
                if (options != nullptr) {
                    GDALWarpAppOptionsFree(options);
                }
            }
        };

        using GdalDatasetPtr =
            std::unique_ptr<
            GDALDataset,
            GdalDatasetDeleter>;

        using VectorTranslateOptionsPtr =
            std::unique_ptr<
            GDALVectorTranslateOptions,
            VectorTranslateOptionsDeleter>;

        using WarpOptionsPtr =
            std::unique_ptr<
            GDALWarpAppOptions,
            WarpOptionsDeleter>;

        QString GdalErrorText(
            const QString& fallback_message) {
            const QString gdal_message =
                QString::fromUtf8(
                    CPLGetLastErrorMsg())
                .trimmed();

            return gdal_message.isEmpty()
                ? fallback_message
                : QStringLiteral("%1：%2")
                .arg(
                    fallback_message,
                    gdal_message);
        }

        QString NormalizedExistingPath(
            const QString& file_path) {
            const QFileInfo file_info(file_path);
            const QString canonical_path =
                file_info.canonicalFilePath();

            return QDir::cleanPath(
                canonical_path.isEmpty()
                ? file_info.absoluteFilePath()
                : canonical_path);
        }

        bool PathsReferToSameFile(
            const QString& first_path,
            const QString& second_path) {
            return NormalizedExistingPath(first_path)
                .compare(
                    QDir::cleanPath(
                        QFileInfo(second_path)
                        .absoluteFilePath()),
                    Qt::CaseInsensitive) == 0;
        }

        OperationResult ValidateConversionPaths(
            const QString& source_path,
            const QString& output_path) {
            if (source_path.trimmed().isEmpty()) {
                return OperationResult::Fail(
                    QStringLiteral("源文件路径为空。"));
            }

            if (output_path.trimmed().isEmpty()) {
                return OperationResult::Fail(
                    QStringLiteral("输出文件路径为空。"));
            }

            const QFileInfo source_info(source_path);

            if (!source_info.exists() ||
                !source_info.isFile()) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "源文件不存在或不是普通文件：%1")
                    .arg(
                        QDir::toNativeSeparators(
                            source_info.absoluteFilePath())));
            }

            const QFileInfo output_info(output_path);

            if (PathsReferToSameFile(
                source_info.absoluteFilePath(),
                output_info.absoluteFilePath())) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "输出路径不能与源文件相同，"
                        "禁止覆盖源文件。"));
            }

            if (output_info.exists()) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "输出文件已存在，禁止覆盖：%1")
                    .arg(
                        QDir::toNativeSeparators(
                            output_info.absoluteFilePath())));
            }

            const QFileInfo output_directory_info(
                output_info.absolutePath());

            if (!output_directory_info.exists() ||
                !output_directory_info.isDir()) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "输出目录不存在：%1")
                    .arg(
                        QDir::toNativeSeparators(
                            output_info.absolutePath())));
            }

            if (!output_directory_info.isWritable()) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "输出目录不可写：%1")
                    .arg(
                        QDir::toNativeSeparators(
                            output_info.absolutePath())));
            }

            return OperationResult::Ok();
        }

        QString CreateTemporaryOutputPath(
            const QString& output_path) {
            const QFileInfo output_info(output_path);

            const QString unique_token =
                QUuid::createUuid()
                .toString(QUuid::WithoutBraces);

            const QString temporary_name =
                QStringLiteral(
                    "__crs_tmp_%1_%2.%3")
                .arg(
                    unique_token,
                    output_info.completeBaseName(),
                    output_info.suffix());

            return QDir(output_info.absolutePath())
                .filePath(temporary_name);
        }

        QStringList FindTemporaryDatasetFiles(
            const QString& temporary_path) {
            const QFileInfo temporary_info(
                temporary_path);

            const QString temporary_base_name =
                temporary_info.completeBaseName();

            const QString pattern =
                temporary_base_name +
                QStringLiteral(".*");

            const QFileInfoList entries =
                QDir(temporary_info.absolutePath())
                .entryInfoList(
                    QStringList() << pattern,
                    QDir::Files |
                    QDir::Hidden |
                    QDir::System |
                    QDir::NoDotAndDotDot,
                    QDir::Name);

            QStringList paths;

            for (const QFileInfo& entry : entries) {
                paths.append(entry.absoluteFilePath());
            }

            if (QFileInfo::exists(temporary_path) &&
                !paths.contains(temporary_path)) {
                paths.append(
                    QFileInfo(temporary_path)
                    .absoluteFilePath());
            }

            paths.removeDuplicates();
            return paths;
        }

        class TemporaryDatasetGuard {
        public:
            explicit TemporaryDatasetGuard(
                const QString& temporary_path)
                : temporary_path_(
                    QFileInfo(temporary_path)
                    .absoluteFilePath()) {}

            ~TemporaryDatasetGuard() {
                if (!active_) {
                    return;
                }

                const QStringList temporary_files =
                    FindTemporaryDatasetFiles(
                        temporary_path_);

                for (const QString& file_path :
                    temporary_files) {
                    QFile::remove(file_path);
                }
            }

            TemporaryDatasetGuard(
                const TemporaryDatasetGuard&) = delete;

            TemporaryDatasetGuard& operator=(
                const TemporaryDatasetGuard&) = delete;

            void Release() {
                active_ = false;
            }

        private:
            QString temporary_path_;
            bool active_ = true;
        };

        struct FileMove {
            QString temporary_path;
            QString final_path;
        };

        OperationResult CommitTemporaryDataset(
            const QString& temporary_path,
            const QString& output_path) {
            QStringList temporary_files =
                FindTemporaryDatasetFiles(
                    temporary_path);

            if (temporary_files.isEmpty()) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "临时转换结果不存在，无法提交。"));
            }

            const QFileInfo temporary_info(
                temporary_path);

            const QFileInfo output_info(
                output_path);

            const QString temporary_base_name =
                temporary_info.completeBaseName();

            const QString output_base_name =
                output_info.completeBaseName();

            QVector<FileMove> moves;
            moves.reserve(temporary_files.size());

            for (const QString& temporary_file :
                temporary_files) {
                const QString file_name =
                    QFileInfo(temporary_file)
                    .fileName();

                if (!file_name.startsWith(
                    temporary_base_name,
                    Qt::CaseSensitive)) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "临时文件不属于预期数据集：%1")
                        .arg(
                            QDir::toNativeSeparators(
                                temporary_file)));
                }

                const QString companion_suffix =
                    file_name.mid(
                        temporary_base_name.size());

                const QString final_path =
                    QDir(output_info.absolutePath())
                    .filePath(
                        output_base_name +
                        companion_suffix);

                if (QFileInfo::exists(final_path)) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "目标配套文件已存在，"
                            "禁止覆盖：%1")
                        .arg(
                            QDir::toNativeSeparators(
                                final_path)));
                }

                moves.append({
                    temporary_file,
                    final_path,
                    });
            }

            // 先移动配套文件，最后移动用户指定的主文件。
            // 如果进程在中途异常结束，最终路径至少不会出现
            // “主文件已存在但配套文件不完整”的假成功状态。
            std::stable_sort(
                moves.begin(),
                moves.end(),
                [&temporary_path](
                    const FileMove& first,
                    const FileMove& second) {
                        const bool first_is_main =
                            QFileInfo(first.temporary_path)
                            .absoluteFilePath()
                            .compare(
                                QFileInfo(temporary_path)
                                .absoluteFilePath(),
                                Qt::CaseInsensitive) == 0;

                        const bool second_is_main =
                            QFileInfo(second.temporary_path)
                            .absoluteFilePath()
                            .compare(
                                QFileInfo(temporary_path)
                                .absoluteFilePath(),
                                Qt::CaseInsensitive) == 0;

                        return !first_is_main &&
                            second_is_main;
                });

            int committed_count = 0;

            for (const FileMove& move : moves) {
                if (!QFile::rename(
                    move.temporary_path,
                    move.final_path)) {
                    QStringList rollback_failures;

                    for (int index =
                        committed_count - 1;
                        index >= 0;
                        --index) {
                        const FileMove& committed =
                            moves[index];

                        if (!QFile::rename(
                            committed.final_path,
                            committed.temporary_path)) {
                            rollback_failures.append(
                                QDir::toNativeSeparators(
                                    committed.final_path));
                        }
                    }

                    QString message =
                        QStringLiteral(
                            "提交转换结果失败：%1")
                        .arg(
                            QDir::toNativeSeparators(
                                move.final_path));

                    if (!rollback_failures.isEmpty()) {
                        message += QStringLiteral(
                            "\n以下新生成文件无法自动回滚，"
                            "请人工检查：\n%1")
                            .arg(
                                rollback_failures.join(
                                    QStringLiteral("\n")));
                    }

                    return OperationResult::Fail(
                        message);
                }

                ++committed_count;
            }

            return OperationResult::Ok();
        }

        QString VectorDriverName(
            const QString& output_path) {
            const QString suffix =
                QFileInfo(output_path)
                .suffix()
                .toLower();

            if (suffix == QStringLiteral("shp")) {
                return QStringLiteral(
                    "ESRI Shapefile");
            }

            if (suffix ==
                QStringLiteral("geojson") ||
                suffix == QStringLiteral("json")) {
                return QStringLiteral("GeoJSON");
            }

            if (suffix == QStringLiteral("gpkg")) {
                return QStringLiteral("GPKG");
            }

            return QString();
        }

        QString RasterDriverName(
            const QString& output_path) {
            const QString suffix =
                QFileInfo(output_path)
                .suffix()
                .toLower();

            if (suffix == QStringLiteral("tif") ||
                suffix == QStringLiteral("tiff")) {
                return QStringLiteral("GTiff");
            }

            return QString();
        }

        QString ResamplingName(
            RasterResampling resampling) {
            switch (resampling) {
            case RasterResampling::kNearest:
                return QStringLiteral("near");

            case RasterResampling::kBilinear:
                return QStringLiteral("bilinear");

            case RasterResampling::kCubic:
                return QStringLiteral("cubic");
            }

            return QString();
        }
        struct VectorFieldSignature {
            QString name;
            OGRFieldType type = OFTString;
            OGRFieldSubType subtype = OFSTNone;
            int width = 0;
            int precision = 0;
            bool nullable = true;
        };

        struct VectorLayerSignature {
            OGRwkbGeometryType geometry_type =
                wkbUnknown;

            GIntBig feature_count = 0;

            QVector<VectorFieldSignature> fields;
        };

        GIntBig ReadFeatureCount(OGRLayer* layer) {
            if (layer == nullptr) {
                return -1;
            }

            // Prefer the driver's cached/indexed count. Only force a full
            // scan when the driver reports that a fast count is unavailable.
            const GIntBig fast_count =
                layer->GetFeatureCount(FALSE);

            return fast_count >= 0
                ? fast_count
                : layer->GetFeatureCount(TRUE);
        }

        OperationResult CaptureVectorSignatures(
            GDALDataset* dataset,
            QVector<VectorLayerSignature>* signatures) {
            if (dataset == nullptr ||
                signatures == nullptr) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "矢量元数据校验参数为空。"));
            }

            const int layer_count =
                dataset->GetLayerCount();

            if (layer_count <= 0) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "矢量数据没有可读取图层。"));
            }

            QVector<VectorLayerSignature> next;
            next.reserve(layer_count);

            for (int layer_index = 0;
                layer_index < layer_count;
                ++layer_index) {
                OGRLayer* layer =
                    dataset->GetLayer(layer_index);

                if (layer == nullptr) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "无法读取第 %1 个矢量图层。")
                        .arg(layer_index + 1));
                }

                const GIntBig feature_count =
                    ReadFeatureCount(layer);

                if (feature_count < 0) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "无法统计第 %1 个矢量图层的要素数。")
                        .arg(layer_index + 1));
                }

                OGRFeatureDefn* definition =
                    layer->GetLayerDefn();

                if (definition == nullptr) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "无法读取第 %1 个矢量图层的字段定义。")
                        .arg(layer_index + 1));
                }

                VectorLayerSignature signature;
                signature.geometry_type =
                    layer->GetGeomType();

                signature.feature_count =
                    feature_count;

                const int field_count =
                    definition->GetFieldCount();

                signature.fields.reserve(
                    field_count);

                for (int field_index = 0;
                    field_index < field_count;
                    ++field_index) {
                    const OGRFieldDefn* field =
                        definition->GetFieldDefn(
                            field_index);

                    if (field == nullptr) {
                        return OperationResult::Fail(
                            QStringLiteral(
                                "无法读取第 %1 个图层的"
                                "第 %2 个字段。")
                            .arg(layer_index + 1)
                            .arg(field_index + 1));
                    }

                    signature.fields.append({
                        Utf8OrEmpty(
                            field->GetNameRef()),
                        field->GetType(),
                        field->GetSubType(),
                        field->GetWidth(),
                        field->GetPrecision(),
                        field->IsNullable() != 0,
                        });
                }

                next.append(
                    std::move(signature));
            }

            *signatures = std::move(next);
            return OperationResult::Ok();
        }

        OperationResult ValidateVectorLayerCrs(
            GDALDataset* dataset,
            const QString& target_definition) {
            if (dataset == nullptr) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "矢量数据集为空。"));
            }

            const int layer_count =
                dataset->GetLayerCount();

            for (int layer_index = 0;
                layer_index < layer_count;
                ++layer_index) {
                OGRLayer* layer =
                    dataset->GetLayer(layer_index);

                if (layer == nullptr) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "无法读取第 %1 个矢量图层。")
                        .arg(layer_index + 1));
                }

                const OGRSpatialReference*
                    spatial_reference =
                    layer->GetSpatialRef();

                if (spatial_reference == nullptr) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "第 %1 个矢量图层缺少 CRS。")
                        .arg(layer_index + 1));
                }

                const QString layer_definition =
                    ExportNormalizedWkt(
                        *spatial_reference);

                const CrsValidationResult comparison =
                    CrsService::Compare(
                        layer_definition,
                        target_definition);

                if (!comparison.IsUsable()) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "第 %1 个矢量图层无法转换：%2")
                        .arg(layer_index + 1)
                        .arg(
                            comparison.errors.join(
                                QStringLiteral("；"))));
                }
            }

            return OperationResult::Ok();
        }

        OperationResult ValidateVectorOutput(
            GDALDataset* output_dataset,
            const QVector<VectorLayerSignature>&
            source_signatures,
            const QString& target_definition) {
            if (output_dataset == nullptr) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "转换后的矢量数据集为空。"));
            }

            if (output_dataset->GetLayerCount() !=
                source_signatures.size()) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "转换后图层数发生变化："
                        "源=%1，输出=%2。")
                    .arg(source_signatures.size())
                    .arg(
                        output_dataset->
                        GetLayerCount()));
            }

            for (int layer_index = 0;
                layer_index <
                source_signatures.size();
                ++layer_index) {
                OGRLayer* output_layer =
                    output_dataset->GetLayer(
                        layer_index);

                if (output_layer == nullptr) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "无法读取转换后的第 %1 个图层。")
                        .arg(layer_index + 1));
                }

                const VectorLayerSignature&
                    source_signature =
                    source_signatures[layer_index];

                if (ReadFeatureCount(output_layer) !=
                    source_signature.feature_count) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "第 %1 个图层的要素数发生变化。")
                        .arg(layer_index + 1));
                }

                if (output_layer->GetGeomType() !=
                    source_signature.geometry_type) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "第 %1 个图层的几何类型发生变化："
                            "源=%2，输出=%3。")
                        .arg(layer_index + 1)
                        .arg(
                            QString::fromUtf8(
                                OGRGeometryTypeToName(
                                    source_signature
                                    .geometry_type)))
                        .arg(
                            QString::fromUtf8(
                                OGRGeometryTypeToName(
                                    output_layer->
                                    GetGeomType()))));
                }

                OGRFeatureDefn* output_definition =
                    output_layer->GetLayerDefn();

                if (output_definition == nullptr) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "无法读取转换后的第 %1 个"
                            "图层字段定义。")
                        .arg(layer_index + 1));
                }

                if (output_definition->
                    GetFieldCount() !=
                    source_signature.fields.size()) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "第 %1 个图层的字段数发生变化。")
                        .arg(layer_index + 1));
                }

                for (int field_index = 0;
                    field_index <
                    source_signature.fields.size();
                    ++field_index) {
                    const OGRFieldDefn* output_field =
                        output_definition->
                        GetFieldDefn(field_index);

                    const VectorFieldSignature&
                        source_field =
                        source_signature
                        .fields[field_index];

                    const bool width_changed =
                        output_field != nullptr &&
                        source_field.width > 0 &&
                        output_field->GetWidth() > 0 &&
                        output_field->GetWidth() !=
                        source_field.width;

                    const bool precision_changed =
                        output_field != nullptr &&
                        source_field.precision > 0 &&
                        output_field->GetPrecision() > 0 &&
                        output_field->GetPrecision() !=
                        source_field.precision;

                    if (output_field == nullptr ||
                        Utf8OrEmpty(
                            output_field->GetNameRef()) !=
                        source_field.name ||
                        output_field->GetType() !=
                        source_field.type ||
                        output_field->GetSubType() !=
                        source_field.subtype ||
                        width_changed ||
                        precision_changed) {
                        return OperationResult::Fail(
                            QStringLiteral(
                                "第 %1 个图层的第 %2 个字段"
                                "名称、逻辑类型或有效宽度/精度发生变化。")
                            .arg(layer_index + 1)
                            .arg(field_index + 1));
                    }
                }

                const OGRSpatialReference*
                    output_spatial_reference =
                    output_layer->GetSpatialRef();

                if (output_spatial_reference ==
                    nullptr) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "转换后的第 %1 个图层缺少 CRS。")
                        .arg(layer_index + 1));
                }

                const CrsValidationResult comparison =
                    CrsService::Compare(
                        ExportNormalizedWkt(
                            *output_spatial_reference),
                        target_definition);

                if (!comparison.IsUsable() ||
                    !comparison.is_same) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "转换后的第 %1 个图层 CRS "
                            "与目标 CRS 不完全一致。")
                        .arg(layer_index + 1));
                }
            }

            return OperationResult::Ok();
        }
        struct RasterBandSignature {
            GDALDataType data_type =
                GDT_Unknown;

            bool has_no_data = false;
            double no_data_value = 0.0;

            GDALColorInterp color_interpretation =
                GCI_Undefined;

            QVector<GDALColorEntry> color_entries;
        };

        struct RasterSignature {
            int width = 0;
            int height = 0;

            QVector<RasterBandSignature> bands;

            std::array<double, 6> geo_transform = {
                0.0,
                0.0,
                0.0,
                0.0,
                0.0,
                0.0,
            };

            bool has_geo_transform = false;
            QString projection_wkt;
            MapExtent extent;
        };

        bool EqualNumericValue(
            double first,
            double second) {
            if (std::isnan(first) &&
                std::isnan(second)) {
                return true;
            }

            if (!std::isfinite(first) ||
                !std::isfinite(second)) {
                return first == second;
            }

            const double scale =
                std::max({
                    1.0,
                    std::abs(first),
                    std::abs(second),
                    });

            return std::abs(first - second) <=
                1.0e-12 * scale;
        }

        MapExtent CalculateRasterExtent(
            const std::array<double, 6>& transform,
            int width,
            int height) {
            const auto transform_corner =
                [&transform](
                    double column,
                    double row) {
                        return QPointF(
                            transform[0] +
                            column * transform[1] +
                            row * transform[2],
                            transform[3] +
                            column * transform[4] +
                            row * transform[5]);
                };

            const std::array<QPointF, 4>
                corners = {
                    transform_corner(0.0, 0.0),
                    transform_corner(
                        static_cast<double>(width),
                        0.0),
                    transform_corner(
                        0.0,
                        static_cast<double>(height)),
                    transform_corner(
                        static_cast<double>(width),
                        static_cast<double>(height)),
            };

            MapExtent extent = {
                corners[0].x(),
                corners[0].y(),
                corners[0].x(),
                corners[0].y(),
            };

            for (const QPointF& corner : corners) {
                extent.min_x =
                    std::min(
                        extent.min_x,
                        corner.x());

                extent.min_y =
                    std::min(
                        extent.min_y,
                        corner.y());

                extent.max_x =
                    std::max(
                        extent.max_x,
                        corner.x());

                extent.max_y =
                    std::max(
                        extent.max_y,
                        corner.y());
            }

            return extent;
        }

        OperationResult CaptureRasterSignature(
            GDALDataset* dataset,
            RasterSignature* signature) {
            if (dataset == nullptr ||
                signature == nullptr) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "栅格元数据校验参数为空。"));
            }

            RasterSignature next;
            next.width =
                dataset->GetRasterXSize();

            next.height =
                dataset->GetRasterYSize();

            const int band_count =
                dataset->GetRasterCount();

            if (next.width <= 0 ||
                next.height <= 0 ||
                band_count <= 0) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "栅格尺寸或波段数无效。"));
            }

            const char* projection =
                dataset->GetProjectionRef();

            next.projection_wkt =
                projection == nullptr
                ? QString()
                : QString::fromUtf8(projection);

            double raw_transform[6] = {
                0.0,
                0.0,
                0.0,
                0.0,
                0.0,
                0.0,
            };

            if (dataset->GetGeoTransform(
                raw_transform) != CE_None) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "栅格缺少有效仿射变换。"));
            }

            std::copy(
                std::begin(raw_transform),
                std::end(raw_transform),
                next.geo_transform.begin());

            next.has_geo_transform = true;

            const double column_size =
                std::hypot(
                    raw_transform[1],
                    raw_transform[4]);

            const double row_size =
                std::hypot(
                    raw_transform[2],
                    raw_transform[5]);

            if (!std::isfinite(column_size) ||
                !std::isfinite(row_size) ||
                column_size <= 0.0 ||
                row_size <= 0.0) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "栅格像元大小非法或不合理。"));
            }

            next.extent =
                CalculateRasterExtent(
                    next.geo_transform,
                    next.width,
                    next.height);

            next.bands.reserve(band_count);

            for (int band_index = 1;
                band_index <= band_count;
                ++band_index) {
                GDALRasterBand* band =
                    dataset->GetRasterBand(
                        band_index);

                if (band == nullptr) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "无法读取第 %1 个栅格波段。")
                        .arg(band_index));
                }

                RasterBandSignature band_signature;
                band_signature.data_type =
                    band->GetRasterDataType();

                int has_no_data = FALSE;
                band_signature.no_data_value =
                    band->GetNoDataValue(
                        &has_no_data);

                band_signature.has_no_data =
                    has_no_data != FALSE;

                band_signature.color_interpretation =
                    band->GetColorInterpretation();

                const GDALColorTable* color_table =
                    band->GetColorTable();

                if (color_table != nullptr) {
                    const int entry_count =
                        color_table->
                        GetColorEntryCount();

                    band_signature
                        .color_entries
                        .reserve(entry_count);

                    for (int entry_index = 0;
                        entry_index < entry_count;
                        ++entry_index) {
                        const GDALColorEntry* entry =
                            color_table->
                            GetColorEntry(entry_index);

                        if (entry != nullptr) {
                            band_signature
                                .color_entries
                                .append(*entry);
                        }
                    }
                }

                next.bands.append(
                    std::move(band_signature));
            }

            *signature = std::move(next);
            return OperationResult::Ok();
        }

        bool EqualColorEntry(
            const GDALColorEntry& first,
            const GDALColorEntry& second) {
            return first.c1 == second.c1 &&
                first.c2 == second.c2 &&
                first.c3 == second.c3 &&
                first.c4 == second.c4;
        }

        OperationResult ValidateRasterOutput(
            const RasterSignature& source,
            const RasterSignature& output,
            const QString& target_definition) {
            if (source.bands.size() !=
                output.bands.size()) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "转换后波段数发生变化："
                        "源=%1，输出=%2。")
                    .arg(source.bands.size())
                    .arg(output.bands.size()));
            }

            if (output.width <= 0 ||
                output.height <= 0 ||
                !output.has_geo_transform) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "转换后的栅格尺寸或仿射变换无效。"));
            }

            for (int index = 0;
                index < source.bands.size();
                ++index) {
                const RasterBandSignature&
                    source_band =
                    source.bands[index];

                const RasterBandSignature&
                    output_band =
                    output.bands[index];

                if (source_band.data_type !=
                    output_band.data_type) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "第 %1 个波段的数据类型发生变化："
                            "源=%2，输出=%3。")
                        .arg(index + 1)
                        .arg(
                            QString::fromUtf8(
                                GDALGetDataTypeName(
                                    source_band
                                    .data_type)))
                        .arg(
                            QString::fromUtf8(
                                GDALGetDataTypeName(
                                    output_band
                                    .data_type))));
                }

                if (source_band.has_no_data !=
                    output_band.has_no_data ||
                    (source_band.has_no_data &&
                        !EqualNumericValue(
                            source_band.no_data_value,
                            output_band.no_data_value))) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "第 %1 个波段的 NoData "
                            "定义未被完整保留。")
                        .arg(index + 1));
                }

                if (source_band
                    .color_interpretation !=
                    output_band
                    .color_interpretation) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "第 %1 个波段的颜色解释发生变化。")
                        .arg(index + 1));
                }

                if (source_band
                    .color_entries.size() !=
                    output_band
                    .color_entries.size()) {
                    return OperationResult::Fail(
                        QStringLiteral(
                            "第 %1 个波段的颜色表长度发生变化。")
                        .arg(index + 1));
                }

                for (int entry_index = 0;
                    entry_index <
                    source_band
                    .color_entries.size();
                    ++entry_index) {
                    if (!EqualColorEntry(
                        source_band
                        .color_entries[entry_index],
                        output_band
                        .color_entries[entry_index])) {
                        return OperationResult::Fail(
                            QStringLiteral(
                                "第 %1 个波段的颜色表"
                                "第 %2 项发生变化。")
                            .arg(index + 1)
                            .arg(entry_index));
                    }
                }
            }

            const CrsValidationResult comparison =
                CrsService::Compare(
                    output.projection_wkt,
                    target_definition);

            if (!comparison.IsUsable() ||
                !comparison.is_same) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "转换后栅格 CRS 与目标 CRS "
                        "不完全一致。"));
            }

            return OperationResult::Ok();
        }
    }  // namespace

    CrsInfo CrsService::ParseDefinition(
        const QString& definition) {
        CrsInfo info;
        info.has_crs =
            !definition.trimmed().isEmpty();

        if (!info.has_crs) {
            return info;
        }

        QString parse_error;

        SpatialReferencePtr spatial_reference =
            ParseSpatialReference(
                definition,
                &parse_error);

        if (spatial_reference == nullptr) {
            return info;
        }

        info.is_parseable = true;
        info.name =
            Utf8OrEmpty(
                spatial_reference->GetName());

        info.is_geographic =
            spatial_reference->IsGeographic() != 0;

        info.is_projected =
            spatial_reference->IsProjected() != 0;

        info.datum =
            ReadDatum(*spatial_reference);

        info.ellipsoid =
            ReadEllipsoid(*spatial_reference);

        const char* unit_name = nullptr;

        if (info.is_geographic) {
            info.unit_to_si_factor =
                spatial_reference->GetAngularUnits(
                    &unit_name);
        }
        else if (info.is_projected) {
            info.unit_to_si_factor =
                spatial_reference->GetLinearUnits(
                    &unit_name);
        }

        info.unit_name =
            Utf8OrEmpty(unit_name);

        // AutoIdentifyEPSG 只用于补充 authority，
        // 不能作为解析成功与否的条件。
        SpatialReferencePtr identified(
            spatial_reference->Clone());

        if (identified != nullptr) {
            identified->AutoIdentifyEPSG();

            info.authority =
                Utf8OrEmpty(
                    identified->GetAuthorityName(
                        nullptr));

            info.code =
                Utf8OrEmpty(
                    identified->GetAuthorityCode(
                        nullptr));
        }

        info.axis_order =
            ReadAxisOrder(*spatial_reference);

        info.normalized_wkt =
            ExportNormalizedWkt(
                *spatial_reference);

        return info;
    }

    CrsValidationResult CrsService::Compare(
        const QString& source_definition,
        const QString& target_definition) {
        CrsValidationResult result;

        result.source =
            ParseDefinition(source_definition);

        result.target =
            ParseDefinition(target_definition);

        if (!result.source.has_crs) {
            result.relation =
                CrsRelation::kMissing;

            result.errors.append(
                QStringLiteral(
                    "源数据缺少 CRS。Shapefile 请检查同名 .prj；"
                    "CSV 必须由用户明确输入源 EPSG/WKT。"));
            return result;
        }

        if (!result.source.is_parseable) {
            result.relation =
                CrsRelation::kInvalid;

            result.errors.append(
                QStringLiteral(
                    "源 CRS 非法或 ArcGIS WKT 无法解析。"
                    "请在 ArcGIS 中重新导出完整 .prj，"
                    "或提供明确 EPSG 编号。"));
            return result;
        }

        if (!result.target.has_crs ||
            !result.target.is_parseable) {
            result.relation =
                result.target.has_crs
                ? CrsRelation::kInvalid
                : CrsRelation::kMissing;

            result.errors.append(
                QStringLiteral(
                    "当前分类图缺少可解析的目标 CRS。"));
            return result;
        }

        QString source_error;
        QString target_error;

        SpatialReferencePtr source =
            ParseSpatialReference(
                result.source.normalized_wkt,
                &source_error);

        SpatialReferencePtr target =
            ParseSpatialReference(
                result.target.normalized_wkt,
                &target_error);

        if (source == nullptr || target == nullptr) {
            result.relation =
                CrsRelation::kInvalid;

            result.errors.append(
                QStringLiteral(
                    "规范化 CRS 无法重新解析。"));
            return result;
        }

        result.is_same =
            source->IsSame(target.get()) != 0;

        result.has_same_geographic_datum =
            source->IsSameGeogCS(
                target.get()) != 0;

        if (result.is_same) {
            result.relation =
                CrsRelation::kExact;

            result.can_transform = true;
            return result;
        }

        CoordinateTransformationPtr strict_transform =
            CreateStrictTransformation(
                *source,
                *target);

        if (strict_transform == nullptr) {
            CoordinateTransformationPtr
                permissive_transform(
                    OGRCreateCoordinateTransformation(
                        source.get(),
                        target.get()),
                    OGRCoordinateTransformation::
                    DestroyCT);

            result.relation =
                CrsRelation::kNotConvertible;

            if (permissive_transform != nullptr) {
                result.errors.append(
                    QStringLiteral(
                        "PROJ 只能建立近似/ballpark datum "
                        "transformation。当前软件禁止静默使用该转换。"
                        "请安装该坐标操作所需的 PROJ 格网文件，"
                        "或先使用 ArcGIS/QGIS 将数据转换到明确的目标 CRS。"));
            }
            else {
                result.errors.append(
                    QStringLiteral(
                        "无法在源 CRS 和分类图 CRS 之间"
                        "建立坐标转换。"));
            }

            return result;
        }

        result.can_transform = true;

        if (result.has_same_geographic_datum) {
            result.relation =
                CrsRelation::
                kSameDatumDifferentProjection;

            result.warnings.append(
                QStringLiteral(
                    "地理基准一致，但投影定义不同；"
                    "导入时将转换到分类图 CRS。"));
        }
        else {
            result.relation =
                CrsRelation::kConvertible;

            result.warnings.append(
                QStringLiteral(
                    "源 CRS 与目标 CRS 的地理基准不同，"
                    "已建立禁止 ballpark 的转换定义；"
                    "实际坐标仍将在范围或点转换阶段复验。"));
        }

        return result;
    }
    CrsValidationResult CrsService::ValidateDataset(
        const QString& file_path,
        const QString& target_definition,
        const MapExtent& target_extent,
        bool has_target_extent,
        const QString& explicit_source_definition,
        CrsDatasetType dataset_type) {
        CrsValidationResult result;

        const QString absolute_path =
            QFileInfo(file_path).absoluteFilePath();

        QString source_definition =
            explicit_source_definition.trimmed();

        MapExtent source_extent;
        bool has_source_extent = false;

        // 即使调用方提供显式源 CRS，也必须先确认文件真实存在且可读。
        // 显式定义只覆盖数据集内嵌 CRS，不得绕过数据集边界校验。
        {
            EnsureGdalInitialized();

            unsigned int open_flags = GDAL_OF_READONLY;

            switch (dataset_type) {
            case CrsDatasetType::kRaster:
                open_flags |= GDAL_OF_RASTER;
                break;

            case CrsDatasetType::kVector:
                open_flags |= GDAL_OF_VECTOR;
                break;

            case CrsDatasetType::kAuto:
                open_flags |=
                    GDAL_OF_RASTER |
                    GDAL_OF_VECTOR;
                break;
            }

            const QByteArray absolute_path_utf8 =
                absolute_path.toUtf8();

            GDALDataset* dataset =
                static_cast<GDALDataset*>(
                    GDALOpenEx(
                        absolute_path_utf8.constData(),
                        open_flags,
                        nullptr,
                        nullptr,
                        nullptr));

            if (dataset == nullptr) {
                result.relation =
                    CrsRelation::kInvalid;

                result.errors.append(
                    QStringLiteral(
                        "GDAL 无法打开数据文件：%1")
                    .arg(
                        QDir::toNativeSeparators(
                            absolute_path)));

                return result;
            }

            const bool read_as_raster =
                dataset_type == CrsDatasetType::kRaster ||
                (dataset_type == CrsDatasetType::kAuto &&
                    dataset->GetRasterCount() > 0);

            if (read_as_raster) {
                if (dataset->GetRasterCount() <= 0) {
                    GDALClose(dataset);

                    result.relation =
                        CrsRelation::kInvalid;

                    result.errors.append(
                        QStringLiteral(
                            "文件不能作为栅格数据读取，"
                            "或栅格没有有效波段。"));

                    return result;
                }
                const char* projection =
                    dataset->GetProjectionRef();

                if (source_definition.isEmpty() && projection != nullptr) {
                    source_definition =
                        QString::fromUtf8(
                            projection);
                }

                double geo_transform[6] = {
                    0.0,
                    0.0,
                    0.0,
                    0.0,
                    0.0,
                    0.0,
                };

                if (dataset->GetGeoTransform(
                    geo_transform) == CE_None) {
                    const int width =
                        dataset->GetRasterXSize();

                    const int height =
                        dataset->GetRasterYSize();

                    const auto transform_corner =
                        [geo_transform](
                            double column,
                            double row) {
                                return QPointF(
                                    geo_transform[0] +
                                    column *
                                    geo_transform[1] +
                                    row *
                                    geo_transform[2],
                                    geo_transform[3] +
                                    column *
                                    geo_transform[4] +
                                    row *
                                    geo_transform[5]);
                        };

                    const std::array<QPointF, 4>
                        corners = {
                            transform_corner(
                                0.0,
                                0.0),
                            transform_corner(
                                static_cast<double>(
                                    width),
                                0.0),
                            transform_corner(
                                0.0,
                                static_cast<double>(
                                    height)),
                            transform_corner(
                                static_cast<double>(
                                    width),
                                static_cast<double>(
                                    height)),
                    };

                    source_extent.min_x =
                        source_extent.max_x =
                        corners[0].x();

                    source_extent.min_y =
                        source_extent.max_y =
                        corners[0].y();

                    for (const QPointF& corner :
                        corners) {
                        source_extent.min_x =
                            std::min(
                                source_extent.min_x,
                                corner.x());

                        source_extent.min_y =
                            std::min(
                                source_extent.min_y,
                                corner.y());

                        source_extent.max_x =
                            std::max(
                                source_extent.max_x,
                                corner.x());

                        source_extent.max_y =
                            std::max(
                                source_extent.max_y,
                                corner.y());
                    }

                    has_source_extent = true;
                }
            }
            else {
                if (dataset->GetLayerCount() <= 0) {
                    GDALClose(dataset);

                    result.relation =
                        CrsRelation::kInvalid;

                    result.errors.append(
                        QStringLiteral(
                            "文件不能作为矢量数据读取，"
                            "或矢量数据没有有效图层。"));

                    return result;
                }
                OGRLayer* layer =
                    dataset->GetLayer(0);

                if (layer == nullptr) {
                    GDALClose(dataset);

                    result.relation =
                        CrsRelation::kInvalid;

                    result.errors.append(
                        QStringLiteral(
                            "矢量文件没有可读取的图层。"));

                    return result;
                }

                const OGRSpatialReference*
                    spatial_reference =
                    layer->GetSpatialRef();

                if (source_definition.isEmpty() && spatial_reference != nullptr) {
                    source_definition =
                        ExportNormalizedWkt(
                            *spatial_reference);
                }

                OGREnvelope envelope;

                if (layer->GetExtent(
                    &envelope,
                    TRUE) == OGRERR_NONE) {
                    source_extent.min_x =
                        envelope.MinX;

                    source_extent.min_y =
                        envelope.MinY;

                    source_extent.max_x =
                        envelope.MaxX;

                    source_extent.max_y =
                        envelope.MaxY;

                    has_source_extent = true;
                }
            }

            GDALClose(dataset);

            // Shapefile 图层未返回 CRS 时，进一步区分缺失和非法 .prj。
            if (source_definition
                .trimmed()
                .isEmpty() &&
                QFileInfo(absolute_path)
                .suffix()
                .compare(
                    QStringLiteral("shp"),
                    Qt::CaseInsensitive) == 0) {
                const QFileInfo shape_info(
                    absolute_path);

                const QString prj_path =
                    QDir(shape_info.absolutePath())
                    .filePath(
                        shape_info.completeBaseName() +
                        QStringLiteral(".prj"));

                QFile prj_file(prj_path);

                if (prj_file.exists()) {
                    if (!prj_file.open(
                        QIODevice::ReadOnly |
                        QIODevice::Text)) {
                        result.relation =
                            CrsRelation::kInvalid;

                        result.errors.append(
                            QStringLiteral(
                                "存在同名 .prj，但无法读取：%1")
                            .arg(
                                QDir::toNativeSeparators(
                                    prj_path)));

                        return result;
                    }

                    source_definition =
                        QString::fromUtf8(
                            prj_file.readAll())
                        .trimmed();
                }
            }
        }

        result =
            Compare(
                source_definition,
                target_definition);

        if (!result.IsUsable()) {
            return result;
        }

        if (!has_source_extent) {
            result.warnings.append(
                QStringLiteral(
                    "数据没有可用空间范围，"
                    "无法执行范围与相交检查。"));

            return result;
        }

        result.extent_checked = true;

        if (result.is_same) {
            result.transformed_extent =
                source_extent;
        }
        else {
            QString parse_error;

            SpatialReferencePtr source =
                ParseSpatialReference(
                    result.source.normalized_wkt,
                    &parse_error);

            SpatialReferencePtr target =
                ParseSpatialReference(
                    result.target.normalized_wkt,
                    &parse_error);

            if (source == nullptr ||
                target == nullptr) {
                result.errors.append(
                    QStringLiteral(
                        "范围检查时无法重新建立 CRS。"));

                return result;
            }

            CoordinateTransformationPtr transform =
                CreateStrictTransformation(
                    *source,
                    *target);

            if (transform == nullptr) {
                result.errors.append(
                    QStringLiteral(
                        "无法建立严格的范围转换。"));

                return result;
            }

            double min_x = 0.0;
            double min_y = 0.0;
            double max_x = 0.0;
            double max_y = 0.0;

            // 21 个边界加密点可降低非线性投影只转换四角造成的误判。
            if (!transform->TransformBounds(
                source_extent.min_x,
                source_extent.min_y,
                source_extent.max_x,
                source_extent.max_y,
                &min_x,
                &min_y,
                &max_x,
                &max_y,
                21)) {
                result.errors.append(
                    QStringLiteral(
                        "源数据范围无法转换到分类图 CRS。"));

                return result;
            }

            result.transformed_extent = {
                min_x,
                min_y,
                max_x,
                max_y,
            };
        }

        const MapExtent& transformed =
            result.transformed_extent;

        result.extent_is_reasonable =
            std::isfinite(transformed.min_x) &&
            std::isfinite(transformed.min_y) &&
            std::isfinite(transformed.max_x) &&
            std::isfinite(transformed.max_y) &&
            transformed.min_x <=
            transformed.max_x &&
            transformed.min_y <=
            transformed.max_y &&
            std::abs(transformed.min_x) <
            1.0e15 &&
            std::abs(transformed.min_y) <
            1.0e15 &&
            std::abs(transformed.max_x) <
            1.0e15 &&
            std::abs(transformed.max_y) <
            1.0e15;

        if (result.extent_is_reasonable &&
            result.target.is_geographic) {
            result.extent_is_reasonable =
                transformed.min_x >=
                -180.000001 &&
                transformed.max_x <=
                180.000001 &&
                transformed.min_y >=
                -90.000001 &&
                transformed.max_y <=
                90.000001;
        }

        if (!result.extent_is_reasonable) {
            result.errors.append(
                QStringLiteral(
                    "转换后的空间范围非法或明显不合理。"));

            return result;
        }

        if (has_target_extent) {
            result.intersects_target =
                transformed.max_x >=
                target_extent.min_x &&
                transformed.min_x <=
                target_extent.max_x &&
                transformed.max_y >=
                target_extent.min_y &&
                transformed.min_y <=
                target_extent.max_y;

            if (!result.intersects_target) {
                result.warnings.append(
                    QStringLiteral(
                        "转换后的数据范围与分类栅格"
                        "没有空间相交。"));
            }
        }

        return result;
    }
    OperationResult CrsService::ConvertVectorFile(
        const QString& source_path,
        const QString& output_path,
        const QString& target_definition) {
        const OperationResult path_result =
            ValidateConversionPaths(
                source_path,
                output_path);

        if (!path_result.ok) {
            return path_result;
        }

        const QString driver_name =
            VectorDriverName(output_path);

        if (driver_name.isEmpty()) {
            return OperationResult::Fail(
                QStringLiteral(
                    "不支持该矢量输出格式。"
                    "当前仅允许 .shp、.geojson/.json、.gpkg。"));
        }

        const CrsInfo target_info =
            ParseDefinition(
                target_definition);

        if (!target_info.has_crs ||
            !target_info.is_parseable ||
            target_info.normalized_wkt.isEmpty()) {
            return OperationResult::Fail(
                QStringLiteral(
                    "目标 CRS 缺失或无法解析。"));
        }

        EnsureGdalInitialized();
        CPLErrorReset();

        const QByteArray source_path_utf8 =
            QFileInfo(source_path)
            .absoluteFilePath()
            .toUtf8();

        GdalDatasetPtr source_dataset(
            static_cast<GDALDataset*>(
                GDALOpenEx(
                    source_path_utf8.constData(),
                    GDAL_OF_READONLY |
                    GDAL_OF_VECTOR,
                    nullptr,
                    nullptr,
                    nullptr)));

        if (source_dataset == nullptr) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "GDAL 无法打开源矢量文件")));
        }

        QVector<VectorLayerSignature>
            source_signatures;

        const OperationResult signature_result =
            CaptureVectorSignatures(
                source_dataset.get(),
                &source_signatures);

        if (!signature_result.ok) {
            return signature_result;
        }
        if (source_signatures.size() != 1) {
            return OperationResult::Fail(
                QStringLiteral(
                    "当前单文件坐标转换仅支持包含一个图层的"
                    "矢量数据。检测到 %1 个图层。"
                    "请先导出需要转换的单个图层，"
                    "或后续增加图层选择功能。")
                .arg(source_signatures.size()));
        }
        const OperationResult source_crs_result =
            ValidateVectorLayerCrs(
                source_dataset.get(),
                target_info.normalized_wkt);

        if (!source_crs_result.ok) {
            return source_crs_result;
        }

        const MapExtent empty_extent;

        const CrsValidationResult
            source_validation =
            ValidateDataset(
                source_path,
                target_info.normalized_wkt,
                empty_extent,
                false,
                QString(),
                CrsDatasetType::kVector);

        if (!source_validation.IsUsable()) {
            return OperationResult::Fail(
                source_validation.errors.join(
                    QStringLiteral("；")));
        }

        if (source_validation.extent_checked &&
            !source_validation
            .extent_is_reasonable) {
            return OperationResult::Fail(
                QStringLiteral(
                    "源矢量转换后的范围不合理。"));
        }

        const QString temporary_path =
            CreateTemporaryOutputPath(
                output_path);

        TemporaryDatasetGuard temporary_guard(
            temporary_path);

        CPLStringList arguments;

        const QByteArray driver_name_utf8 =
            driver_name.toUtf8();

        const QByteArray target_wkt_utf8 =
            target_info.normalized_wkt.toUtf8();

        arguments.AddString("-f");
        arguments.AddString(
            driver_name_utf8.constData());

        arguments.AddString("-t_srs");
        arguments.AddString(
            target_wkt_utf8.constData());

        // GDAL 3.11+：实际转换阶段禁止 ballpark，
        // 并要求使用 PROJ 所知的最佳转换操作。
        arguments.AddString("-ct_opt");
        arguments.AddString(
            "ALLOW_BALLPARK=NO");

        arguments.AddString("-ct_opt");
        arguments.AddString(
            "ONLY_BEST=YES");

        // Shapefile 的中文属性明确使用 UTF-8，
        // 并由驱动生成对应 .cpg。
        if (driver_name ==
            QStringLiteral(
                "ESRI Shapefile")) {
            arguments.AddString("-lco");
            arguments.AddString(
                "ENCODING=UTF-8");
        }

        VectorTranslateOptionsPtr options(
            GDALVectorTranslateOptionsNew(
                arguments.List(),
                nullptr));

        if (options == nullptr) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "无法创建矢量转换参数")));
        }

        const QByteArray temporary_path_utf8 =
            temporary_path.toUtf8();

        GDALDatasetH source_handles[] = {
            static_cast<GDALDatasetH>(
                source_dataset.get()),
        };

        int usage_error = FALSE;

        CPLErrorReset();

        GdalDatasetPtr output_dataset(
            static_cast<GDALDataset*>(
                GDALVectorTranslate(
                    temporary_path_utf8.constData(),
                    nullptr,
                    1,
                    source_handles,
                    options.get(),
                    &usage_error)));

        if (usage_error != FALSE) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "矢量转换参数无效")));
        }

        if (output_dataset == nullptr) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "矢量坐标转换失败")));
        }

        // 先关闭写入对象，使所有图层、字段和配套文件真正落盘。
        output_dataset.reset();
        options.reset();
        source_dataset.reset();

        GdalDatasetPtr persisted_output_dataset(
            static_cast<GDALDataset*>(
                GDALOpenEx(
                    temporary_path_utf8.constData(),
                    GDAL_OF_READONLY |
                    GDAL_OF_VECTOR,
                    nullptr,
                    nullptr,
                    nullptr)));

        if (persisted_output_dataset == nullptr) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "无法重新打开落盘后的临时矢量输出")));
        }

        const OperationResult persisted_metadata_result =
            ValidateVectorOutput(
                persisted_output_dataset.get(),
                source_signatures,
                target_info.normalized_wkt);

        if (!persisted_metadata_result.ok) {
            return OperationResult::Fail(
                QStringLiteral(
                    "临时矢量输出落盘后校验失败：%1")
                .arg(persisted_metadata_result.message));
        }

        // Windows 提交文件前必须释放只读句柄。
        persisted_output_dataset.reset();

        const CrsValidationResult
            final_crs_validation =
            ValidateDataset(
                temporary_path,
                target_info.normalized_wkt,
                empty_extent,
                false,
                QString(),
                CrsDatasetType::kVector);

        if (!final_crs_validation.IsUsable()) {
            return OperationResult::Fail(
                QStringLiteral(
                    "临时矢量输出复查失败：%1")
                .arg(
                    final_crs_validation
                    .errors.join(
                        QStringLiteral("；"))));
        }

        if (!final_crs_validation.is_same) {
            return OperationResult::Fail(
                QStringLiteral(
                    "临时矢量输出 CRS "
                    "与目标 CRS 不完全一致。"));
        }

        if (final_crs_validation.extent_checked &&
            !final_crs_validation
            .extent_is_reasonable) {
            return OperationResult::Fail(
                QStringLiteral(
                    "临时矢量输出范围不合理。"));
        }

        const OperationResult commit_result =
            CommitTemporaryDataset(
                temporary_path,
                output_path);

        if (!commit_result.ok) {
            return commit_result;
        }

        temporary_guard.Release();

        return OperationResult::Ok(
            QStringLiteral(
                "矢量坐标转换成功：%1")
            .arg(
                QDir::toNativeSeparators(
                    QFileInfo(output_path)
                    .absoluteFilePath())));
    }
    OperationResult CrsService::ConvertRasterFile(
        const QString& source_path,
        const QString& output_path,
        const QString& target_definition,
        RasterContentType content_type,
        RasterResampling resampling) {
        const OperationResult path_result =
            ValidateConversionPaths(
                source_path,
                output_path);

        if (!path_result.ok) {
            return path_result;
        }

        const QString driver_name =
            RasterDriverName(output_path);

        if (driver_name.isEmpty()) {
            return OperationResult::Fail(
                QStringLiteral(
                    "不支持该栅格输出格式。"
                    "当前坐标转换仅输出 GeoTIFF "
                    "（.tif/.tiff）。"));
        }

        if (content_type ==
            RasterContentType::kClassification &&
            resampling !=
            RasterResampling::kNearest) {
            return OperationResult::Fail(
                QStringLiteral(
                    "分类栅格只能使用最近邻重采样，"
                    "禁止使用双线性或三次重采样。"));
        }

        const QString resampling_name =
            ResamplingName(resampling);

        if (resampling_name.isEmpty()) {
            return OperationResult::Fail(
                QStringLiteral(
                    "未知的栅格重采样方法。"));
        }

        const CrsInfo target_info =
            ParseDefinition(
                target_definition);

        if (!target_info.has_crs ||
            !target_info.is_parseable ||
            target_info.normalized_wkt.isEmpty()) {
            return OperationResult::Fail(
                QStringLiteral(
                    "目标 CRS 缺失或无法解析。"));
        }

        const MapExtent empty_extent;

        const CrsValidationResult
            source_crs_validation =
            ValidateDataset(
                source_path,
                target_info.normalized_wkt,
                empty_extent,
                false);

        if (!source_crs_validation.IsUsable()) {
            return OperationResult::Fail(
                source_crs_validation
                .errors.join(
                    QStringLiteral("；")));
        }

        if (source_crs_validation.extent_checked &&
            !source_crs_validation
            .extent_is_reasonable) {
            return OperationResult::Fail(
                QStringLiteral(
                    "源栅格转换后的空间范围不合理。"));
        }

        EnsureGdalInitialized();
        CPLErrorReset();

        const QByteArray source_path_utf8 =
            QFileInfo(source_path)
            .absoluteFilePath()
            .toUtf8();

        GdalDatasetPtr source_dataset(
            static_cast<GDALDataset*>(
                GDALOpenEx(
                    source_path_utf8.constData(),
                    GDAL_OF_READONLY |
                    GDAL_OF_RASTER,
                    nullptr,
                    nullptr,
                    nullptr)));

        if (source_dataset == nullptr) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "GDAL 无法打开源栅格文件")));
        }

        RasterSignature source_signature;

        const OperationResult
            source_signature_result =
            CaptureRasterSignature(
                source_dataset.get(),
                &source_signature);

        if (!source_signature_result.ok) {
            return source_signature_result;
        }

        // GeoTIFF 的像元数据类型是数据集级约束。
        // 若源数据不同波段使用不同类型，强制输出单一
        // GeoTIFF 会导致至少一个波段类型变化，因此拒绝。
        const GDALDataType output_data_type =
            source_signature
            .bands
            .first()
            .data_type;

        for (int index = 1;
            index <
            source_signature.bands.size();
            ++index) {
            if (source_signature
                .bands[index]
                .data_type !=
                output_data_type) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "源栅格各波段数据类型不一致，"
                        "GeoTIFF 无法在不改变类型的前提下"
                        "完成本次转换。"));
            }
        }

        const char* data_type_name =
            GDALGetDataTypeName(
                output_data_type);

        if (data_type_name == nullptr ||
            QByteArray(data_type_name).isEmpty()) {
            return OperationResult::Fail(
                QStringLiteral(
                    "无法识别源栅格数据类型。"));
        }

        const QString temporary_path =
            CreateTemporaryOutputPath(
                output_path);

        TemporaryDatasetGuard temporary_guard(
            temporary_path);

        CPLStringList arguments;

        const QByteArray driver_name_utf8 =
            driver_name.toUtf8();

        const QByteArray target_wkt_utf8 =
            target_info.normalized_wkt.toUtf8();

        const QByteArray resampling_utf8 =
            resampling_name.toUtf8();

        arguments.AddString("-of");
        arguments.AddString(
            driver_name_utf8.constData());

        arguments.AddString("-t_srs");
        arguments.AddString(
            target_wkt_utf8.constData());

        arguments.AddString("-r");
        arguments.AddString(
            resampling_utf8.constData());

        arguments.AddString("-ot");
        arguments.AddString(
            data_type_name);

        // 实际 Warp 过程中禁止 ballpark，
        // 并要求 PROJ 所知的最佳坐标操作。
        arguments.AddString("-to");
        arguments.AddString(
            "ALLOW_BALLPARK=NO");

        arguments.AddString("-to");
        arguments.AddString(
            "ONLY_BEST=YES");

        // 不使用已有 overview，避免分类栅格实际上使用
        // 与本次指定方法不同的 overview 重采样结果。
        arguments.AddString("-ovr");
        arguments.AddString("NONE");

        // 复制各波段颜色解释。
        arguments.AddString("-setci");

        // 大文件时自动使用 BigTIFF，不改变小文件格式。
        arguments.AddString("-co");
        arguments.AddString(
            "BIGTIFF=IF_SAFER");

        WarpOptionsPtr options(
            GDALWarpAppOptionsNew(
                arguments.List(),
                nullptr));

        if (options == nullptr) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "无法创建栅格 Warp 参数")));
        }

        const QByteArray temporary_path_utf8 =
            temporary_path.toUtf8();

        GDALDatasetH source_handles[] = {
            static_cast<GDALDatasetH>(
                source_dataset.get()),
        };

        int usage_error = FALSE;

        CPLErrorReset();

        GdalDatasetPtr output_dataset(
            static_cast<GDALDataset*>(
                GDALWarp(
                    temporary_path_utf8.constData(),
                    nullptr,
                    1,
                    source_handles,
                    options.get(),
                    &usage_error)));

        if (usage_error != FALSE) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "栅格 Warp 参数无效")));
        }

        if (output_dataset == nullptr) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "栅格坐标转换失败")));
        }

        // 先关闭 GDALWarp 输出，确保 GeoTIFF 目录、NoData、
// 颜色表及所有波段元数据已经写入磁盘。
        output_dataset.reset();
        options.reset();
        source_dataset.reset();

        GdalDatasetPtr persisted_output_dataset(
            static_cast<GDALDataset*>(
                GDALOpenEx(
                    temporary_path_utf8.constData(),
                    GDAL_OF_READONLY |
                    GDAL_OF_RASTER,
                    nullptr,
                    nullptr,
                    nullptr)));

        if (persisted_output_dataset == nullptr) {
            return OperationResult::Fail(
                GdalErrorText(
                    QStringLiteral(
                        "无法重新打开落盘后的临时栅格输出")));
        }

        RasterSignature output_signature;

        const OperationResult output_signature_result =
            CaptureRasterSignature(
                persisted_output_dataset.get(),
                &output_signature);

        if (!output_signature_result.ok) {
            return OperationResult::Fail(
                QStringLiteral(
                    "临时栅格输出落盘后元数据读取失败：%1")
                .arg(output_signature_result.message));
        }

        const OperationResult metadata_validation_result =
            ValidateRasterOutput(
                source_signature,
                output_signature,
                target_info.normalized_wkt);

        if (!metadata_validation_result.ok) {
            return OperationResult::Fail(
                QStringLiteral(
                    "临时栅格输出落盘后校验失败：%1")
                .arg(metadata_validation_result.message));
        }

        persisted_output_dataset.reset();

        // 再独立检查 CRS 和范围。
        const CrsValidationResult
            output_crs_validation =
            ValidateDataset(
                temporary_path,
                target_info.normalized_wkt,
                empty_extent,
                false);

        if (!output_crs_validation.IsUsable()) {
            return OperationResult::Fail(
                QStringLiteral(
                    "临时栅格输出复查失败：%1")
                .arg(
                    output_crs_validation
                    .errors.join(
                        QStringLiteral("；"))));
        }

        if (!output_crs_validation.is_same) {
            return OperationResult::Fail(
                QStringLiteral(
                    "临时栅格输出 CRS "
                    "与目标 CRS 不完全一致。"));
        }

        if (!output_crs_validation.extent_checked ||
            !output_crs_validation
            .extent_is_reasonable) {
            return OperationResult::Fail(
                QStringLiteral(
                    "临时栅格输出范围缺失或不合理。"));
        }

        // 用最终输出范围反查源栅格转换后的范围，
        // 至少必须发生空间相交。
        const CrsValidationResult
            intersection_validation =
            ValidateDataset(
                source_path,
                target_info.normalized_wkt,
                output_signature.extent,
                true);

        if (!intersection_validation.IsUsable()) {
            return OperationResult::Fail(
                intersection_validation
                .errors.join(
                    QStringLiteral("；")));
        }

        if (!intersection_validation.extent_checked ||
            !intersection_validation
            .extent_is_reasonable) {
            return OperationResult::Fail(
                QStringLiteral(
                    "源栅格转换后的范围无法通过复查。"));
        }

        if (!intersection_validation
            .intersects_target) {
            return OperationResult::Fail(
                QStringLiteral(
                    "转换后的栅格范围与源栅格"
                    "转换范围没有空间相交。"));
        }

        const MapExtent& expected_extent =
            intersection_validation.transformed_extent;

        const MapExtent& actual_extent =
            output_signature.extent;

        const double output_x_resolution =
            std::hypot(
                output_signature.geo_transform[1],
                output_signature.geo_transform[4]);

        const double output_y_resolution =
            std::hypot(
                output_signature.geo_transform[2],
                output_signature.geo_transform[5]);

        if (!std::isfinite(output_x_resolution) ||
            !std::isfinite(output_y_resolution) ||
            output_x_resolution <= 0.0 ||
            output_y_resolution <= 0.0) {
            return OperationResult::Fail(
                QStringLiteral(
                    "转换后栅格的像元大小非法。"));
        }

        // GDAL 建议输出范围允许存在约两个目标像元的边界扩展。
        const double x_tolerance =
            std::max(
                output_x_resolution * 2.0,
                std::abs(
                    expected_extent.max_x -
                    expected_extent.min_x) *
                1.0e-8);

        const double y_tolerance =
            std::max(
                output_y_resolution * 2.0,
                std::abs(
                    expected_extent.max_y -
                    expected_extent.min_y) *
                1.0e-8);

        const bool extent_matches =
            std::abs(
                actual_extent.min_x -
                expected_extent.min_x) <=
            x_tolerance &&
            std::abs(
                actual_extent.max_x -
                expected_extent.max_x) <=
            x_tolerance &&
            std::abs(
                actual_extent.min_y -
                expected_extent.min_y) <=
            y_tolerance &&
            std::abs(
                actual_extent.max_y -
                expected_extent.max_y) <=
            y_tolerance;

        if (!extent_matches) {
            return OperationResult::Fail(
                QStringLiteral(
                    "转换后的栅格范围与源栅格的目标 CRS "
                    "范围偏差超过两个目标像元。"
                    "可能存在异常的像元大小或范围裁剪。"));
        }

        const long double source_pixel_count =
            static_cast<long double>(
                source_signature.width) *
            static_cast<long double>(
                source_signature.height);

        const long double output_pixel_count =
            static_cast<long double>(
                output_signature.width) *
            static_cast<long double>(
                output_signature.height);

        if (source_pixel_count <= 0.0L ||
            output_pixel_count <= 0.0L ||
            output_pixel_count >
            source_pixel_count * 100.0L ||
            source_pixel_count >
            output_pixel_count * 100.0L) {
            return OperationResult::Fail(
                QStringLiteral(
                    "转换前后像元数量相差超过 100 倍，"
                    "输出像元大小可能不合理。"));
        }

        const OperationResult commit_result =
            CommitTemporaryDataset(
                temporary_path,
                output_path);

        if (!commit_result.ok) {
            return commit_result;
        }

        temporary_guard.Release();

        return OperationResult::Ok(
            QStringLiteral(
                "栅格坐标转换成功：%1")
            .arg(
                QDir::toNativeSeparators(
                    QFileInfo(output_path)
                    .absoluteFilePath())));
    }
    OperationResult CrsService::TransformPoints(
        const QString& source_definition,
        const QString& target_definition,
        QVector<QPointF>* points) {
        if (points == nullptr) {
            return OperationResult::Fail(
                "Point output is null");
        }

        const CrsValidationResult validation =
            Compare(
                source_definition,
                target_definition);

        if (!validation.IsUsable()) {
            return OperationResult::Fail(
                validation.errors.join(
                    QStringLiteral("；")));
        }

        // 在同 CRS 快速返回前也必须校验输入，避免 NaN/Inf 被调用方
        // 当成“无需转换”的有效坐标继续写入 CSV 或数据集。
        for (int index = 0; index < points->size(); ++index) {
            const QPointF& point = points->at(index);

            if (!std::isfinite(point.x()) ||
                !std::isfinite(point.y())) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "第 %1 个坐标不是有限数值。")
                    .arg(index + 1));
            }
        }

        if (validation.is_same) {
            return OperationResult::Ok();
        }

        QString error_message;

        SpatialReferencePtr source =
            ParseSpatialReference(
                validation.source.normalized_wkt,
                &error_message);

        SpatialReferencePtr target =
            ParseSpatialReference(
                validation.target.normalized_wkt,
                &error_message);

        CoordinateTransformationPtr transform =
            CreateStrictTransformation(
                *source,
                *target);

        if (transform == nullptr) {
            return OperationResult::Fail(
                "Cannot create strict coordinate transformation");
        }

        const int point_count = points->size();
        QVector<double> x_values(point_count);
        QVector<double> y_values(point_count);

        for (int index = 0; index < point_count; ++index) {
            x_values[index] = points->at(index).x();
            y_values[index] = points->at(index).y();
        }

        // OGR 支持一次提交整批坐标。相比逐点调用 Transform(1, ...)，
        // 大数据导入只跨越一次 OGR/PROJ 边界，显著降低函数调用开销。
        QVector<int> point_success(point_count, FALSE);
        const bool all_transformed =
            transform->Transform(
                point_count,
                x_values.data(),
                y_values.data(),
                nullptr,
                point_success.data()) != FALSE;

        int first_failed_index = -1;

        for (int index = 0; index < point_count; ++index) {
            if (point_success[index] == FALSE ||
                !std::isfinite(x_values[index]) ||
                !std::isfinite(y_values[index])) {
                first_failed_index = index;
                break;
            }
        }

        if (first_failed_index >= 0) {
            return OperationResult::Fail(
                QStringLiteral(
                    "第 %1 个坐标转换失败。")
                .arg(first_failed_index + 1));
        }

        if (!all_transformed) {
            return OperationResult::Fail(
                QStringLiteral(
                    "批量坐标转换失败，PROJ 未返回具体失败点。"));
        }

        QVector<QPointF> transformed(point_count);

        for (int index = 0; index < point_count; ++index) {
            transformed[index] = QPointF(
                x_values[index],
                y_values[index]);
        }

        // 所有点成功后再提交，避免部分转换。
        *points = std::move(transformed);

        return OperationResult::Ok(
            "Points transformed successfully");
    }
    QString CrsService::RelationToString(
        CrsRelation relation) {
        switch (relation) {
        case CrsRelation::kNotCompared:
            return QStringLiteral("未比较");

        case CrsRelation::kExact:
            return QStringLiteral("完全一致");

            case CrsRelation::
            kSameDatumDifferentProjection:
                return QStringLiteral(
                    "地理基准一致但投影不同");

            case CrsRelation::kConvertible:
                return QStringLiteral("可转换");

            case CrsRelation::kMissing:
                return QStringLiteral("缺失 CRS");

            case CrsRelation::kInvalid:
                return QStringLiteral("非法 CRS");

            case CrsRelation::kNotConvertible:
                return QStringLiteral("无法安全转换");
        }

        return QStringLiteral("未知");
    }
    QString CrsService::Wgs84UtmDefinition(
        int zone,
        bool north) {
        if (zone < 1 || zone > 60) {
            return QString();
        }

        const int epsg =
            (north ? 32600 : 32700) + zone;

        return QStringLiteral("EPSG:%1")
            .arg(epsg);
    }

}  // namespace sampling
