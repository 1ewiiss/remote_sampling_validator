#include "src/ui/remote_sampling_validator.h"

#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <utility>
#include <QAction>

#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QSettings>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextBrowser>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QTransform>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#include <cpl_vsi.h>

#include "src/core/raster_reader.h"
#include "src/core/seed47_process.h"
#include "src/ui/map_canvas.h"
#include "src/ui/ui_theme.h"

namespace {

constexpr int kMaxSeed47Budget = 800;
constexpr int kFixedSeed47Seed = 47;
// Qt's JSON writer serializes integers as IEEE-754 doubles. Larger values
// would be silently rounded before reaching the Python worker.
constexpr qint64 kMaxSeed47JsonInteger = 9007199254740991LL;

constexpr int kSeed47ProjectVersion = 1;

struct InputFile {
    QString path;
    bool optional = false;
    bool classification = false;
};

QVector<InputFile> InputFiles(const QJsonObject& inputs) {
    QVector<InputFile> files;
    for (const auto* key : {"product_tiff", "spectral_tiff"}) {
        const QString path = inputs.value(key).toString();
        if (!path.isEmpty()) {
            const bool classification = qstrcmp(key, "product_tiff") == 0;
            files.append({path, false, classification});
            // GDAL can read masks and metadata from these files alongside a TIFF.
            files.append({path + ".msk", true, classification});
            files.append({path + ".aux.xml", true, classification});
        }
    }
    const QString model = inputs.value("model_dir").toString();
    if (!model.isEmpty()) {
        files.append({QDir(model).filePath("manifest.json")});
    }
    return files;
}

QString DefaultModelDirectory() {
    const QString configured = qEnvironmentVariable("SEED47_MODEL_DIR");
    if (!configured.isEmpty()) {
        return QFileInfo(configured).absoluteFilePath();
    }
    const QString relative = QStringLiteral("models/Seed47_Model_Handoff");
    for (const QString& start : {QCoreApplication::applicationDirPath(), QDir::currentPath()}) {
        QDir directory(start);
        do {
            const QString candidate = directory.absoluteFilePath(relative);
            if (QFileInfo::exists(QDir(candidate).filePath("manifest.json"))) {
                return candidate;
            }
        } while (directory.cdUp());
    }
    return QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(relative);
}

QJsonObject FindRunById(const QJsonObject& project, const QString& run_id) {
    if (run_id.isEmpty()) {
        return {};
    }
    for (const QJsonValue& value : project.value("runs").toArray()) {
        const QJsonObject run = value.toObject();
        if (run.value("run_id").toString() == run_id) {
            return run;
        }
    }
    return {};
}

QColor TemporaryPaletteColor(qint64 code) {
    static const QColor palette[] = {
        QColor("#3B73B9"),
        QColor("#B45A43"),
        QColor("#E0BF86"),
        QColor("#E9EEF2"),
        QColor("#2F6B48"),
        QColor("#E8C84D"),
        QColor("#9FC47F"),
    };
    if (code >= 1 && code <= 7) {
        return palette[code - 1];
    }
    const quint64 hashed = static_cast<quint64>(code) * 11400714819323198485ull;
    const double hue = static_cast<double>((hashed >> 32) & 0xFFFFu) / 65535.0;
    return QColor::fromHsvF(hue, 0.55, 0.82);
}

QString PaletteSourceLabel(const QString& source) {
    if (source == "embedded") return QObject::tr("使用影像内嵌色表");
    if (source == "saved") return QObject::tr("使用已保存配色");
    if (source == "custom") return QObject::tr("使用自定义配色");
    if (source == "mixed") return QObject::tr("部分原色 + 临时配色");
    return QObject::tr("临时配色（可点击色块调整或导入配色）");
}

QString FileSha256(const QString& path, const std::atomic_bool* cancelled = nullptr) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) return {};
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    while (!file.atEnd()) {
        if (cancelled && cancelled->load()) return {};
        const qint64 count = file.read(buffer.data(), buffer.size());
        if (count <= 0) return {};
        hash.addData(buffer.constData(), static_cast<int>(count));
    }
    return QString::fromLatin1(hash.result().toHex());
}

QJsonObject FingerprintInputs(const QJsonObject& inputs, const QJsonObject& saved = {},
    const std::atomic_bool* cancelled = nullptr) {
    QJsonObject fingerprints;
    for (const InputFile& file : InputFiles(inputs)) {
        const QJsonValue previous = saved.value(file.path);
        fingerprints.insert(file.path, previous.isString() ? previous.toString() : FileSha256(file.path, cancelled));
    }
    return fingerprints;
}

struct InputIssues {
    QStringList messages;
    bool classification_available = true;
};

InputIssues CheckInputs(const QJsonObject& inputs, const QJsonObject& fingerprints,
    QHash<QString, QString>* checked, bool check_model_files) {
    InputIssues issues;
    for (const InputFile& file : InputFiles(inputs)) {
        if (!checked->contains(file.path)) {
            checked->insert(file.path, FileSha256(file.path));
        }
        const QString actual = checked->value(file.path);
        const QJsonValue expected = fingerprints.value(file.path);
        QString message;
        if (actual.isEmpty() && (!file.optional || QFileInfo::exists(file.path)
            || !expected.toString().isEmpty())) {
            message = QObject::tr("土地覆盖精度评估所需文件缺失或无法读取：%1");
        } else if (expected.isString() && actual != expected.toString()) {
            message = QObject::tr("土地覆盖精度评估输入内容已变化：%1");
        }
        if (!message.isEmpty()) {
            issues.messages.append(message.arg(QDir::toNativeSeparators(file.path)));
            if (file.classification) {
                issues.classification_available = false;
            }
        }
    }
    const QString model = inputs.value("model_dir").toString();
    if (check_model_files && !model.isEmpty()) {
        const QDir directory(model);
        QFile manifest(directory.filePath("manifest.json"));
        QJsonArray files;
        if (manifest.open(QIODevice::ReadOnly)) {
            files = QJsonDocument::fromJson(manifest.readAll()).object().value("files").toArray();
        }
        QStringList required{"model_inference.py"};
        for (const QJsonValue& value : files) {
            const QString relative = value.toObject().value("path").toString();
            // Only check runtime files under this model directory.
            if (QDir::cleanPath(relative) == relative && QDir::isRelativePath(relative)
                && (relative.startsWith("models/") || relative.startsWith("risk_b/")
                    || relative.startsWith("layer_ppo/"))) {
                required.append(relative);
            }
        }
        for (const QString& relative : required) {
            const QFileInfo file(directory.filePath(relative));
            if (!file.isFile() || !file.isReadable()) {
                issues.messages.append(QObject::tr("评估模型文件缺失或无法读取：%1")
                    .arg(QDir::toNativeSeparators(file.absoluteFilePath())));
            }
        }
    }
    return issues;
}

bool IsSha256(const QJsonValue& value) {
    const QByteArray digest = value.toString().toLatin1();
    return digest.size() == 64 && QByteArray::fromHex(digest).toHex() == digest;
}

bool IsRatio(const QJsonValue& value) {
    const double ratio = value.toDouble(-1);
    return ratio >= 0 && ratio <= 1;
}


bool ValidReviewPlan(const QJsonObject& plan, const QJsonObject& result) {
    const QJsonObject settings = plan.value("parameters").toObject();
    const QJsonValue low = settings.value("t_low");
    const QJsonValue high = settings.value("t_review");
    const QString mode = settings.value("review_mode").toString();
    const QJsonObject ratios = settings.value("review_ratios").toObject();
    const QJsonArray samples = result.value("points").toArray();
    const QJsonArray rows = plan.value("points").toArray();
    if (plan.value("version").toInt() != 1 || result.value("run_id") != plan.value("sample_run_id")
        || !IsSha256(plan.value("audit_seed")) || !IsRatio(low) || !IsRatio(high)
        || low.toDouble() >= high.toDouble() || (mode != "full" && mode != "random")
        || (mode == "random" && (!IsRatio(ratios.value("low")) || !IsRatio(ratios.value("medium"))))
        || samples.isEmpty() || rows.size() != samples.size()) {
        return false;
    }

    struct ReviewCell {
        int size = 0;
        QJsonArray required_ids;
    };
    std::map<std::pair<int, QString>, ReviewCell> cells;
    for (int i = 0; i < rows.size(); ++i) {
        const QJsonObject sample = samples.at(i).toObject();
        const QJsonObject row = rows.at(i).toObject();
        const double lon = row.value("longitude").toDouble(181);
        const double lat = row.value("latitude").toDouble(91);
        const double risk = sample.value("risk").toDouble();
        const QString group = risk <= low.toDouble() ? "low" : (risk <= high.toDouble() ? "medium" : "high");
        if (row.value("point_id") != sample.value("point_id") || row.value("review_group").toString() != group
            || !row.value("required").isBool() || !(lon >= -180 && lon <= 180 && lat >= -90 && lat <= 90)) {
            return false;
        }
        auto& cell = cells[{sample.value("layer").toInt(), group}];
        ++cell.size;
        if (row.value("required").toBool()) {
            cell.required_ids.append(row.value("point_id"));
        }
    }

    for (const QJsonValue& value : plan.value("cells").toArray()) {
        const QJsonObject entry = value.toObject();
        const QString group = entry.value("review_group").toString();
        const auto cell = cells.find({entry.value("layer").toInt(-1), group});
        const int size = entry.value("m").toInt();
        const int count = entry.value("k").toInt();
        if (cell == cells.end() || size != cell->second.size || count < 1 || count > size
            || ((group == "high" || mode == "full") && count != size)
            || count != cell->second.required_ids.size()
            || entry.value("required_point_ids").toArray() != cell->second.required_ids) {
            return false;
        }
        cells.erase(cell);
    }
    return cells.empty();
}


bool ValidInterpretation(const QJsonObject& value, const QJsonObject& plan, const QJsonArray& codes) {
    const QJsonArray points = plan.value("points").toArray();
    const QJsonArray records = value.value("records").toArray();
    if (value.value("version").toInt() != 1 || points.isEmpty() || records.size() != points.size()
        || value.value("sample_run_id") != plan.value("sample_run_id")) {
        return false;
    }
    int labelled = 0;
    for (int i = 0; i < records.size(); ++i) {
        const QJsonObject record = records.at(i).toObject();
        const QJsonObject point = points.at(i).toObject();
        const QJsonValue reference = record.value("reference_code");
        if (record.value("point_id") != point.value("point_id")
            || !record.value("image_date").isString() || !record.value("notes").isString()
            || (reference.isNull() ? point.value("required").toBool() : !codes.contains(reference))) {
            return false;
        }
        if (!reference.isNull()) {
            ++labelled;
        }
    }
    const QString mode = labelled == points.size() ? "full" : "random";
    return value.value("labelled").toInt(-1) == labelled && value.value("mode").toString() == mode;
}

bool SaveGeneratedFile(const QString& source, const QString& target, const QByteArray& signature,
    QString* error, bool allow_overwrite = true) {
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly) || !input.peek(signature.size()).startsWith(signature)) {
        *error = QObject::tr("无法读取待导出的文件：%1").arg(QDir::toNativeSeparators(source));
        return false;
    }

    auto copy = [&input](QFileDevice& output) {
        char buffer[64 * 1024];
        qint64 read = input.read(buffer, sizeof(buffer));
        while (read > 0 && output.write(buffer, read) == read) {
            read = input.read(buffer, sizeof(buffer));
        }
        return read == 0;
    };
    QString detail;
    if (allow_overwrite) {
        QSaveFile output(target);
        if (output.open(QIODevice::WriteOnly) && copy(output) && output.commit()) return true;
        detail = output.errorString();
    } else {
        // A file may have appeared while the worker was running. Rename without replacing it.
        QTemporaryFile output(target + ".XXXXXX");
        if (output.open() && copy(output) && output.flush() && output.rename(target)) {
            output.setAutoRemove(false);
            return true;
        }
        detail = output.errorString();
    }
    *error = QObject::tr("无法保存文件：%1\n%2").arg(QDir::toNativeSeparators(target),
        input.error() == QFileDevice::NoError ? detail : input.errorString());
    return false;
}

QString NowUtc() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QJsonObject PublishedRun(const QJsonObject& project) {
    const QJsonValue run_id = project.value("published_result").toObject().value("run_id");
    if (run_id.isString()) {
        for (const QJsonValue& value : project.value("runs").toArray()) {
            const QJsonObject run = value.toObject();
            if (run.value("run_id") == run_id) {
                return run;
            }
        }
    }
    return {};
}

bool ResultSamples(const QJsonObject& result, QVector<sampling::Sample>* samples) {
    const QJsonObject grid = result.value("grid").toObject();
    const QJsonArray t = grid.value("transform").toArray();
    const int width = grid.value("width").toInt();
    const int height = grid.value("height").toInt();
    if (t.size() != 6 || width <= 0 || height <= 0 || grid.value("crs").toString().isEmpty()) {
        return false;
    }
    for (const QJsonValue& coefficient : t) {
        if (!coefficient.isDouble() || !std::isfinite(coefficient.toDouble())) {
            return false;
        }
    }
    const QTransform pixel_to_map(t[0].toDouble(), t[3].toDouble(), t[1].toDouble(),
        t[4].toDouble(), t[2].toDouble(), t[5].toDouble());
    const QJsonArray points = result.value("points").toArray();
    if (points.isEmpty() || points.size() > kMaxSeed47Budget) {
        return false;
    }
    samples->reserve(points.size());
    QSet<QString> ids;
    QSet<quint64> pixels;
    for (const QJsonValue& value : points) {
        const QJsonObject point = value.toObject();
        const int row = point.value("row").toInt(-1);
        const int col = point.value("col").toInt(-1);
        const QString id = point.value("point_id").toString();
        const double risk = point.value("risk").toDouble(-1);
        const QJsonValue code = point.value("product_code");
        const quint64 pixel = (quint64(row) << 32) | quint64(col);
        if (row < 0 || row >= height || col < 0 || col >= width
            || point.value("rank").toInt() != samples->size() + 1
            || id.isEmpty() || ids.contains(id) || pixels.contains(pixel)
            || !(risk >= 0 && risk <= 1) || !code.isDouble() || std::trunc(code.toDouble()) != code.toDouble()) {
            return false;
        }
        ids.insert(id);
        pixels.insert(pixel);
        const QPointF xy = pixel_to_map.map(QPointF(col + 0.5, row + 0.5));
        if (!std::isfinite(xy.x()) || !std::isfinite(xy.y())) {
            return false;
        }
        sampling::Sample sample;
        sample.sample_id = samples->size() + 1;
        sample.x = xy.x();
        sample.y = xy.y();
        samples->push_back(sample);
    }
    return true;
}

bool ValidPublishedResult(const QJsonObject& result, const QJsonObject& run) {
    const QJsonObject request = run.value("request").toObject();
    const QJsonObject models = result.value("models").toObject();
    const QJsonObject checkpoint = models.value("seed47_checkpoint").toObject();
    const QJsonObject risks = result.value("risk_summary").toObject();
    const QJsonValue minimum = risks.value("min");
    const QJsonValue maximum = risks.value("max");
    QVector<sampling::Sample> samples;
    if (run.value("status").toString() != "succeeded"
        || result.value("protocol_version").toInt() != 1
        || result.value("job_id") != request.value("job_id")
        || result.value("seed") != request.value("seed")
        || result.value("budget") != request.value("budget")
        || !IsSha256(models.value("b_model_id"))
        || checkpoint.value("seed").toInt() != 47 || checkpoint.value("training_episodes").toInt() != 30400
        || !IsSha256(checkpoint.value("sha256"))
        || !IsRatio(minimum) || !IsRatio(maximum) || minimum.toDouble() > maximum.toDouble()
        || !ResultSamples(result, &samples) || samples.size() != request.value("budget").toInt()) {
        return false;
    }

    const QJsonObject grid = result.value("grid").toObject();
    const double total = grid.value("valid_pixel_count").toDouble(-1);
    const double grid_size = double(grid.value("width").toInt()) * grid.value("height").toInt();
    if (total <= 0 || total >= 0x1p53 || total > grid_size || std::trunc(total) != total) {
        return false;
    }
    QHash<int, int> observed;
    QSet<qint64> selected;
    const QJsonArray codes = request.value("legend_codes").toArray();
    for (const QJsonValue& value : result.value("points").toArray()) {
        const QJsonObject point = value.toObject();
        const int layer = point.value("layer").toInt(-1);
        const double index = point.value("pixel_index").toDouble(-1);
        const double risk = point.value("risk").toDouble();
        if (layer < 0 || index < 0 || index >= total || std::trunc(index) != index
            || selected.contains(static_cast<qint64>(index))
            || point.value("risk_group").toInt(-1) < 0
            || risk < minimum.toDouble() || risk > maximum.toDouble()
            || !codes.contains(point.value("product_code"))) {
            return false;
        }
        selected.insert(static_cast<qint64>(index));
        ++observed[layer];
    }

    qint64 remaining = static_cast<qint64>(total);
    for (const QJsonValue& value : result.value("layers").toArray()) {
        const QJsonObject layer = value.toObject();
        const int id = layer.value("layer").toInt(-1);
        const int n = layer.value("n_h").toInt(-1);
        const double count = layer.value("N_h").toDouble(-1);
        if (id < 0 || n <= 0 || observed.take(id) != n || count < n
            || count > remaining || std::trunc(count) != count) {
            return false;
        }
        remaining -= static_cast<qint64>(count);
    }
    return observed.isEmpty() && remaining == 0;
}


QString RuntimePath(const char* environment_key, const QString& relative_path) {
    const QString configured = qEnvironmentVariable(environment_key);
    if (!configured.isEmpty()) {
        return QFileInfo(configured).absoluteFilePath();
    }

    const QDir application_dir(QCoreApplication::applicationDirPath());
    for (auto directory : {application_dir, QDir::current()}) {
        do {
            const QString candidate = directory.absoluteFilePath(relative_path);
            if (QFileInfo(candidate).isFile()) {
                return candidate;
            }
        } while (directory.cdUp());
    }
    return application_dir.absoluteFilePath(relative_path);
}

QString ReadableTiff(const QLineEdit* field) {
    const QFileInfo file(field->text().trimmed());
    const QString suffix = file.suffix().toLower();
    if ((suffix == "tif" || suffix == "tiff") && file.isFile() && file.isReadable()) {
        return file.absoluteFilePath();
    }
    return {};
}

bool ParseRatio(const QLineEdit* field, double* value) {
    bool ok = false;
    *value = field->text().trimmed().toDouble(&ok);
    return ok && std::isfinite(*value) && *value >= 0 && *value <= 1;
}

bool MatchesEvaluationGrid(const sampling::RasterInfo& info, const QJsonObject& grid) {
    if (!info.has_geo_transform || info.width != grid.value("width").toInt()
        || info.height != grid.value("height").toInt()
        || !sampling::CrsService::Compare(
                info.projection_wkt, grid.value("crs").toString()).is_same) {
        return false;
    }

    // GDAL stores (c, a, b, f, d, e). The worker publishes (a, b, c, d, e, f).
    const std::array<int, 6> gdal_order{1, 2, 0, 4, 5, 3};
    const QJsonArray transform = grid.value("transform").toArray();
    if (transform.size() != int(gdal_order.size())) {
        return false;
    }
    for (int i = 0; i < transform.size(); ++i) {
        if (info.geo_transform[gdal_order[i]] != transform.at(i).toDouble()) {
            return false;
        }
    }
    return true;
}

class Seed47Page final : public QWidget {
public:
    Seed47Page(MapCanvas* map, QWidget* parent, std::function<void()> changed)
        : QWidget(parent), map_(map), changed_(std::move(changed)),
          job_id_(QUuid::createUuid().toString(QUuid::WithoutBraces)) {
        setObjectName("seed47_page");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(12, 12, 12, 12);
        layout->setSpacing(8);

        auto* scroll = new QScrollArea(this);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        auto* body = new QWidget(scroll);
        auto* body_layout = new QVBoxLayout(body);
        body_layout->setContentsMargins(0, 0, 4, 0);

        auto* inputs = new QGroupBox(tr("产品信息"), body);
        auto* input_form = new QFormLayout(inputs);
        input_form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        input_form->setVerticalSpacing(4);
        product_ = AddPath(input_form, tr("分类图"), "seed47_product", false);
        product_->setToolTip(tr("选择带坐标系的单波段分类 GeoTIFF。导入后将自动识别有效编码和图例。"));
        spectral_ = new QLineEdit(this);
        spectral_->setObjectName("seed47_spectral");
        spectral_->hide();
        model_dir_ = new QLineEdit(this);
        model_dir_->setObjectName("seed47_model_dir");
        model_dir_->setText(DefaultModelDirectory());
        model_dir_->hide();
        year_ = AddField(input_form, tr("年份"), "seed47_year");
        year_->setPlaceholderText(tr("四位年份"));
        gee_project_ = AddField(input_form, tr("GEE 项目 ID"), "seed47_gee_project");
        gee_project_->setPlaceholderText(tr("例如 my-project"));
        gee_project_->setToolTip(tr("生成样点时将从 Google Earth Engine 自动下载光谱，请填写有权限的项目 ID。"));

        auto* legend_wrapper = new QWidget(inputs);
        auto* legend_wrapper_layout = new QVBoxLayout(legend_wrapper);
        legend_wrapper_layout->setContentsMargins(0, 0, 0, 0);
        legend_wrapper_layout->setSpacing(4);
        auto* legend_header = new QHBoxLayout();
        auto* legend_title = new QLabel(tr("产品图例"), legend_wrapper);
        UiTheme::SetTextRole(legend_title, UiTheme::TextRole::kSectionTitle);
        legend_header->addWidget(legend_title);
        legend_header->addStretch();
        import_palette_ = new QPushButton(tr("导入配色…"), legend_wrapper);
        import_palette_->setObjectName("seed47_import_palette");
        import_palette_->setToolTip(tr("从 JSON 或 CSV 配色文件导入编码与颜色的对应关系。"));
        import_palette_->setEnabled(false);
        legend_header->addWidget(import_palette_);
        legend_wrapper_layout->addLayout(legend_header);
        palette_status_ = new QLabel(tr("导入分类图后自动识别有效编码"), legend_wrapper);
        palette_status_->setObjectName("seed47_palette_status");
        palette_status_->setWordWrap(true);
        UiTheme::SetTextRole(palette_status_, UiTheme::TextRole::kCaption);
        legend_wrapper_layout->addWidget(palette_status_);
        legend_container_ = new QWidget(legend_wrapper);
        legend_container_->setObjectName("seed47_legend");
        legend_grid_ = new QGridLayout(legend_container_);
        legend_grid_->setContentsMargins(0, 0, 0, 0);
        legend_grid_->setHorizontalSpacing(12);
        legend_grid_->setVerticalSpacing(4);
        legend_grid_->setColumnStretch(0, 1);
        legend_grid_->setColumnStretch(1, 1);
        legend_wrapper_layout->addWidget(legend_container_);
        input_form->addRow(legend_wrapper);
        body_layout->addWidget(inputs);

        auto* parameters = new QGroupBox(tr("抽样与核验"), body);
        auto* parameter_form = new QFormLayout(parameters);
        parameter_form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        parameter_form->setVerticalSpacing(4);
        seed_ = new QLineEdit(this);
        seed_->setObjectName("seed47_seed");
        seed_->setText(QString::number(kFixedSeed47Seed));
        seed_->hide();
        budget_ = AddField(parameter_form, tr("目标样点数"), "seed47_budget");
        budget_->setPlaceholderText(tr("1–%1").arg(kMaxSeed47Budget));
        budget_->setText("800");
        budget_->setToolTip(tr("目标样点数须覆盖全部非空抽样层。实际下限由图中的有效地类和风险分层决定。"));
        low_ = AddField(parameter_form, tr("低风险上限"), "seed47_low");
        review_ = AddField(parameter_form, tr("中风险上限"), "seed47_review");
        low_->setText("0.005");
        review_->setText("0.092537");
        low_->setToolTip(tr("误分类风险小于或等于此值的样点归为低风险。"));
        review_->setToolTip(tr("风险高于低风险上限且不超过此值的样点归为中风险，超过此值才归为高风险。"));
        low_->setPlaceholderText(tr("0–1"));
        review_->setPlaceholderText(tr("大于低风险上限"));
        mode_ = new QComboBox(parameters);
        mode_->setObjectName("seed47_review_mode");
        mode_->addItem(tr("全量核验"), "full");
        mode_->addItem(tr("分层随机核验"), "random");
        mode_->setCurrentIndex(mode_->findData("random"));
        mode_->hide();
        low_ratio_ = AddPercentField(parameter_form, tr("低风险核验比例"), "seed47_low_ratio");
        medium_ratio_ = AddPercentField(parameter_form, tr("中风险核验比例"), "seed47_medium_ratio");
        low_ratio_->setValue(1.0);
        medium_ratio_->setValue(10.0);
        body_layout->addWidget(parameters);
        body_layout->addStretch();
        scroll->setWidget(body);
        layout->addWidget(scroll, 1);

        auto* controls = new QGridLayout();
        start_ = new QPushButton(tr("生成评估样点"), this);
        start_->setObjectName("seed47_start");
        start_->setToolTip(tr("自动从 GEE 获取光谱、运行模型并生成样点，成功后自动保存解译包。"));
        start_->setEnabled(false);
        UiTheme::SetControlRole(start_, UiTheme::ControlRole::kPrimary);
        cancel_ = new QPushButton(tr("取消"), this);
        cancel_->setToolTip(tr("停止本次抽样，保留上次成功生成的样点。"));
        cancel_->setObjectName("seed47_cancel");
        cancel_->setEnabled(false);
        open_package_ = new QPushButton(tr("打开解译包"), this);
        open_package_->setObjectName("seed47_open_package");
        open_package_->setEnabled(false);
        open_package_->setToolTip(tr("用系统默认程序打开最近一次生成的解译包。"));
        export_ = new QPushButton(tr("另存为…"), this);
        export_->setObjectName("seed47_export_review");
        export_->setEnabled(false);
        export_->setToolTip(tr("按当前核验设置生成并另存为 ZIP。若自动打包失败，可在这里重新打包本次样点。"));
        import_ = new QPushButton(tr("导入解译结果…"), this);
        import_->setObjectName("seed47_import_review");
        import_->setEnabled(false);
        import_->setToolTip(tr("选择已填写的 .xlsx 工作簿，校验通过后将参考类别导入当前工程。"));
        retry_packaging_ = new QPushButton(tr("重试打包"), this);
        retry_packaging_->setObjectName("seed47_retry_packaging");
        retry_packaging_->setEnabled(false);
        retry_packaging_->hide();
        retry_packaging_->setToolTip(tr("使用已生成但尚未打包成功的本次样点重新生成解译包，不重新下载或抽样。"));
        controls->addWidget(start_, 0, 0, 1, 2);
        controls->addWidget(cancel_, 0, 2);
        controls->addWidget(open_package_, 1, 0);
        controls->addWidget(export_, 1, 1);
        controls->addWidget(import_, 1, 2);
        controls->addWidget(retry_packaging_, 2, 0, 1, 3);
        layout->addLayout(controls);

        progress_ = new QProgressBar(this);
        progress_->setObjectName("seed47_progress");
        progress_->setAccessibleName(tr("土地覆盖精度评估进度"));
        progress_->setRange(0, 100);
        progress_->setValue(0);
        progress_->setTextVisible(false);
        auto* percent = new QLabel(tr("%1%").arg(progress_->value()), this);
        connect(progress_, &QProgressBar::valueChanged, percent, [percent](int value) {
            percent->setText(tr("%1%").arg(value));
        });
        auto* progress_row = new QHBoxLayout();
        progress_row->addWidget(progress_, 1);
        progress_row->addWidget(percent);
        layout->addLayout(progress_row);

        status_ = new QLabel(this);
        status_->setObjectName("seed47_status");
        status_->setMargin(4);
        status_->setWordWrap(true);
        status_->setTextFormat(Qt::PlainText);
        layout->addWidget(status_);
        summary_ = new QLabel(this);
        summary_->setObjectName("seed47_map_summary");
        summary_->setWordWrap(true);
        summary_->hide();
        UiTheme::SetTextRole(summary_, UiTheme::TextRole::kSecondary);
        layout->addWidget(summary_);
        selected_point_label_ = new QLabel(this);
        selected_point_label_->setObjectName("seed47_selected_point");
        selected_point_label_->setWordWrap(true);
        selected_point_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        selected_point_label_->hide();
        UiTheme::SetTextRole(selected_point_label_, UiTheme::TextRole::kSecondary);
        layout->addWidget(selected_point_label_);
        review_summary_ = new QLabel(this);
        review_summary_->setObjectName("seed47_review_summary");
        review_summary_->setWordWrap(true);
        review_summary_->hide();
        UiTheme::SetTextRole(review_summary_, UiTheme::TextRole::kSecondary);
        layout->addWidget(review_summary_);
        package_label_ = new QLabel(this);
        package_label_->setObjectName("seed47_package_path");
        package_label_->setWordWrap(true);
        package_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        package_label_->hide();
        UiTheme::SetTextRole(package_label_, UiTheme::TextRole::kSecondary);
        layout->addWidget(package_label_);
        points_visible_ = new QCheckBox(tr("显示样点"), this);
        points_visible_->setObjectName("seed47_points_visible");
        points_visible_->setChecked(true);
        points_visible_->setEnabled(false);
        points_visible_->setToolTip(tr("关闭后隐藏全部样点，便于查看被标记遮挡的分类图边界。"));
        layout->addWidget(points_visible_);

        report_ = new QPushButton(tr("生成精度报告…"), this);
        report_->setObjectName("seed47_view_accuracy");
        report_->setEnabled(false);
        report_->setToolTip(tr("根据样点和解译结果计算面积加权精度，完成后打开报告预览，可导出 HTML 或 Excel。"));
        report_status_ = new QLabel(tr("等待导入解译结果"), this);
        report_status_->setObjectName("seed47_report_status");
        UiTheme::SetTextRole(report_status_, UiTheme::TextRole::kSecondary);
        auto* report_row = new QHBoxLayout();
        report_row->addWidget(report_);
        report_row->addWidget(report_status_);
        report_row->addStretch();
        layout->addLayout(report_row);
        connect(report_, &QPushButton::clicked, this, [this] {
            if (report_->isEnabled()) {
                StartReviewJob(ReviewOperation::Accuracy, {}, {});
            }
        });

        connect(export_, &QPushButton::clicked, this, [this] { ExportReview(); });
        connect(import_, &QPushButton::clicked, this, [this] { ImportReview(); });
        connect(open_package_, &QPushButton::clicked, this, [this] { OpenPackage(); });
        connect(retry_packaging_, &QPushButton::clicked, this, [this] { RetryPackaging(); });
        connect(import_palette_, &QPushButton::clicked, this, [this] { ImportPalette(); });
        connect(points_visible_, &QCheckBox::toggled, this, [this](bool visible) {
            if (map_ != nullptr) {
                map_->SetLayerVisible(MapLayerType::kSamplePoints, visible);
            }
            NotifyChanged();
        });
        connect(&review_process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
                FinishReviewJob(code == 0 && status == QProcess::NormalExit,
                    QString::fromUtf8(review_process_.readAllStandardError()).trimmed());
            });
        connect(&review_process_, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    FinishReviewJob(false, review_process_.errorString());
                }
            });
        connect(start_, &QPushButton::clicked, this, [this] { Start(); });
        connect(cancel_, &QPushButton::clicked, this, [this] {
            cancel_->setEnabled(false);
            if (scanning_) {
                scan_cancelled_ = true;
                SetStatus(tr("正在取消分类图检查…"));
                return;
            }
            if (active_review_ && active_review_->publish_pending) {
                SetStatus(tr("正在取消解译包打包…"));
                CancelPackaging();
                return;
            }
            SetStatus(tr("正在取消抽样…"));
            process_->Cancel();
        });
        product_load_timer_ = new QTimer(this);
        product_load_timer_->setSingleShot(true);
        product_load_timer_->setInterval(350);
        connect(product_load_timer_, &QTimer::timeout, this, [this] {
            if (QApplication::activeModalWidget()) {
                product_load_timer_->start();
            } else if (!restoring_ && product_->isEnabled()) {
                LoadProductPreview(false);
            }
        });
        connect(product_, &QLineEdit::textChanged, this, [this] {
            if (restoring_) return;
            // Capture() can run before the debounce timer, even for a path that fails to open.
            if (QFileInfo(product_->text().trimmed()) != QFileInfo(legend_product_)) {
                ClearProductPreview();
            }
            product_load_timer_->start();
        });
        connect(product_, &QLineEdit::editingFinished, this, [this] {
            if (product_->isEnabled()) product_load_timer_->start();
        });
        initial_form_ = ReadForm();
        for (const auto& field : TextFields()) {
            connect(field.second, &QLineEdit::textChanged, this, [this] { NotifyChanged(); });
        }
        for (auto* ratio : {low_ratio_, medium_ratio_}) {
            connect(ratio, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, ratio] {
                if (restoring_) return;
                original_ratios_.remove(ratio);
                ratio->setToolTip({});
                NotifyChanged();
            });
        }
        if (map_ != nullptr) {
            map_->SetCompactSampleStyle(true);
            map_->SetSampleSelectedCallback([this](int index) { UpdateSelectedPoint(index); });
        }
    }

    ~Seed47Page() override {
        StopReviewJob();
        if (map_ != nullptr) {
            map_->SetSampleSelectedCallback({});
        }
    }

    bool IsScanning() const { return scanning_; }
    bool IsReviewBusy() const { return IsScanning() || active_review_ != nullptr || finishing_review_; }
    bool IsBusy() const { return owns_run_ || IsReviewBusy(); }
    std::function<void()> busy_changed;

    QJsonObject Capture(bool fingerprint) {
        const QJsonObject form = ReadForm();
        const QJsonObject colors = LegendColorsJson();
        const bool samples_visible = points_visible_ == nullptr || points_visible_->isChecked();
        if (state_.isEmpty() && form == initial_form_ && colors.isEmpty()
            && samples_visible && !state_.contains("pending")) {
            return {};
        }
        state_.insert("version", kSeed47ProjectVersion);
        state_.insert("job_id", job_id_);
        state_.insert("form", form);
        if (colors.isEmpty()) {
            state_.remove("legend_colors");
        } else {
            state_.insert("legend_colors", colors);
        }
        state_.insert("palette_source", palette_source_);
        state_.insert("map", QJsonObject{{"samples_visible", samples_visible}});
        auto previous = state_.value("form_fingerprints").toObject();
        // Draft metadata follows the preview. The published run retains its original fingerprints.
        for (auto it = preview_fingerprints_.constBegin(); it != preview_fingerprints_.constEnd(); ++it) {
            previous.insert(it.key(), it.value());
        }
        QJsonObject fingerprints;
        if (fingerprint) {
            fingerprints = FingerprintInputs(form, previous);
        } else {
            for (const InputFile& file : InputFiles(form)) {
                if (previous.contains(file.path)) {
                    fingerprints.insert(file.path, previous.value(file.path));
                }
            }
        }
        state_.insert("form_fingerprints", fingerprints);
        if (!state_.contains("runs")) {
            state_.insert("runs", QJsonArray());
            ResetReviewAndReport();
        }
        return state_;
    }

    QStringList Restore(const QJsonObject& state) {
        const QScopedValueRollback<bool> restoring(restoring_, true);
        Q_ASSERT(!IsBusy());
        StopReviewJob();
        product_load_timer_->stop();
        state_ = state;
        published_files_changed_ = false;
        selected_point_index_ = -1;
        job_id_ = state.value("job_id").toString();
        if (state.isEmpty()) {
            job_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        const QJsonObject form = state.isEmpty() ? initial_form_ : state.value("form").toObject();
        for (const auto& field : TextFields()) {
            field.second->setText(form.value(field.first).toString());
        }
        original_ratios_.clear();
        RestoreRatio(low_ratio_, form.value("low_ratio").toString(), 0.01);
        RestoreRatio(medium_ratio_, form.value("medium_ratio").toString(), 0.1);
        mode_->setCurrentIndex(mode_->findData(form.value("review_mode").toString()));
        if (mode_->currentIndex() < 0) {
            mode_->setCurrentIndex(mode_->findData("random"));
        }
        palette_source_ = state.value("palette_source").toString();
        classification_reader_.reset();
        loaded_product_.clear();
        product_fingerprint_.clear();
        preview_fingerprints_ = {};
        legend_product_ = form.value("product_tiff").toString();
        class_counts_.clear();
        loaded_valid_pixel_count_ = 0;
        map_->ClearAllLayers();
        summary_->hide();
        selected_point_label_->hide();
        package_label_->hide();
        {
            const QSignalBlocker blocker(points_visible_);
            points_visible_->setEnabled(false);
            points_visible_->setChecked(
                state.value("map").toObject().value("samples_visible").toBool(true));
        }
        progress_->setValue(0);
        reference_warnings_.clear();
        SetStatus({});
        SetLegendFromStored(form.value("legend").toString(),
            state.value("legend_colors").toObject());
        const QString product_path = form.value("product_tiff").toString();
        if (!product_path.isEmpty()) {
            if (!LoadProductPreview(true)) reference_warnings_.append(status_->text());
        }
        if (legend_rows_.isEmpty()) {
            palette_status_->setText(tr("导入分类图后自动识别有效编码"));
        } else {
            palette_status_->setText(PaletteSourceLabel(palette_source_));
        }
        RefreshReviewSummary();
        RefreshButtons();
        if (state.isEmpty()) {
            return {};
        }

        QJsonArray runs = state_.value("runs").toArray();
        // A saved in-flight run cannot resume in a fresh application session.
        if (!runs.isEmpty() && runs.last().toObject().value("status").toString() == "running") {
            QJsonObject interrupted = runs.last().toObject();
            interrupted.insert("status", "interrupted");
            runs.replace(runs.size() - 1, interrupted);
            state_.insert("runs", runs);
        }

        QHash<QString, QString> checked;
        for (auto it = preview_fingerprints_.begin(); it != preview_fingerprints_.end(); ++it) {
            checked.insert(it.key(), it.value().toString());
        }
        reference_warnings_.append(CheckInputs(form, state_.value("form_fingerprints").toObject(),
            &checked, true).messages);
        const QJsonObject result = state_.value("published_result").toObject();
        if (!result.isEmpty()) {
            const QJsonObject run = PublishedRun(state_);
            const QJsonObject request = run.value("request").toObject();
            const InputIssues published_issues = CheckInputs(request,
                run.value("input_fingerprints").toObject(), &checked, true);
            reference_warnings_.append(published_issues.messages);
            published_files_changed_ = !published_issues.messages.isEmpty();
            if (published_issues.classification_available) DisplayPublishedPoints();
            progress_->setValue(100);
        }
        RefreshButtons();
        reference_warnings_.removeDuplicates();
        QString status = result.isEmpty() ? QString() : tr("已恢复上次成功生成的评估样点。");
        const QString last_status = runs.isEmpty() ? QString() : runs.last().toObject().value("status").toString();
        if (last_status == "failed") {
            status = tr("最近一次运行失败。") + status;
        } else if (last_status == "cancelled") {
            status = tr("最近一次运行已取消。") + status;
        } else if (last_status == "interrupted") {
            status = tr("最近一次运行在保存时尚未完成。") + status;
        }
        if (state_.contains("pending")) {
            status = tr("上次生成的样点尚未完成解译包打包，可点击“重试打包”。") + status;
        }
        SetStatus(status, result.isEmpty() ? UiTheme::FeedbackState::kNone : UiTheme::FeedbackState::kSuccess);
        return reference_warnings_;
    }

    void Bind(sampling::Seed47Process* process) {
        if (process == nullptr) {
            SetStatus(tr("无法连接评估程序。"), UiTheme::FeedbackState::kError);
            return;
        }
        process_ = process;
        RefreshButtons();
        connect(process_, &sampling::Seed47Process::Progress, this, [this](const QJsonObject& event) {
            if (!owns_run_) {
                RefreshButtons();
                return;
            }

            QJsonObject run = LastRun();
            if (!run.contains("run_id")) {
                run.insert("run_id", event.value("run_id"));
                ReplaceLastRun(run);
            }
            const int percent = event.value("percent").toInt();
            progress_->setValue(qBound(0, percent * 9 / 10, 90));
            SetStatus(remote_sampling_validator_internal::Seed47ProgressText(event));
        });
        connect(process_, &sampling::Seed47Process::Finished, this, &Seed47Page::HandleFinished);
    }

private:
    struct LegendRow {
        qint64 code = 0;
        QString name;
        QColor color;
        QLineEdit* name_edit = nullptr;
        QToolButton* color_button = nullptr;
    };

    using TextField = std::pair<const char*, QLineEdit*>;
    std::array<TextField, 9> TextFields() const {
        return {{{"product_tiff", product_}, {"spectral_tiff", spectral_}, {"model_dir", model_dir_},
            {"year", year_}, {"gee_project", gee_project_}, {"seed", seed_}, {"budget", budget_},
            {"t_low", low_}, {"t_review", review_}}};
    }

    void RestoreRatio(QDoubleSpinBox* field, const QString& text, double fallback) {
        bool ok = false;
        const double ratio = text.toDouble(&ok);
        const bool valid = ok && ratio >= 0 && ratio <= 1;
        field->setValue((valid ? ratio : fallback) * 100.0);
        field->setToolTip({});
        if (valid && ReviewFraction(field) != ratio) {
            original_ratios_.insert(field, text);
            field->setToolTip(tr("旧工程核验比例为 %1（0–1）。修改前沿用原值，重新抽样使用界面百分比。").arg(text));
        }
    }

    QString RatioText(const QDoubleSpinBox* field) const {
        return original_ratios_.value(field, QString::number(ReviewFraction(field), 'g', 12));
    }

    static double ReviewFraction(const QDoubleSpinBox* field) {
        // Convert the two-decimal percentage through integer basis points.
        // Decimal ceiling in the worker must see e.g. 0.072, not 0.07200000000000001.
        return qRound(field->value() * 100.0) / 10000.0;
    }

    QJsonObject ReadForm() const {
        QJsonObject form;
        for (const auto& field : TextFields()) {
            form.insert(field.first, field.second->text());
        }
        for (const auto* key : {"product_tiff", "spectral_tiff", "model_dir"}) {
            const QString path = form.value(key).toString().trimmed();
            form.insert(key, path.isEmpty() ? QString() : QFileInfo(path).absoluteFilePath());
        }
        form.insert("low_ratio", RatioText(low_ratio_));
        form.insert("medium_ratio", RatioText(medium_ratio_));
        form.insert("legend", LegendText());
        form.insert("review_mode", mode_->currentData().toString());
        return form;
    }

    QString LegendText() const {
        QStringList lines;
        for (const LegendRow& row : legend_rows_) {
            const QString name = row.name_edit == nullptr
                ? row.name.trimmed() : row.name_edit->text().trimmed();
            lines.append(QString::number(row.code) + "=" + name);
        }
        return lines.join('\n');
    }

    static QString PaletteColorText(const QColor& color) {
        return color.name(color.alpha() == 255 ? QColor::HexRgb : QColor::HexArgb);
    }

    QJsonObject LegendColorsJson() const {
        QJsonObject colors;
        for (const LegendRow& row : legend_rows_) {
            colors.insert(QString::number(row.code), PaletteColorText(row.color));
        }
        return colors;
    }

    void ClearLegendEditor() {
        if (legend_grid_ == nullptr) {
            return;
        }
        while (QLayoutItem* item = legend_grid_->takeAt(0)) {
            if (item->widget() != nullptr) {
                delete item->widget();
            }
            delete item;
        }
        legend_rows_.clear();
    }

    void UpdateLegendColorButton(LegendRow* row) {
        if (row == nullptr || row->color_button == nullptr) {
            return;
        }
        row->color_button->setStyleSheet(
            QStringLiteral("QToolButton { background-color: %1; border: 1px solid #687986; border-radius: 3px; }")
                .arg(PaletteColorText(row->color)));
        row->color_button->setToolTip(
            tr("编码 %1 的颜色：%2，点击调整").arg(row->code).arg(PaletteColorText(row->color)));
    }

    void SetLegendEntries(const QVector<LegendRow>& entries) {
        ClearLegendEditor();
        if (entries.isEmpty()) {
            auto* empty = new QLabel(tr("导入分类图后自动列出有效地类编码"), legend_container_);
            empty->setWordWrap(true);
            UiTheme::SetTextRole(empty, UiTheme::TextRole::kCaption);
            legend_grid_->addWidget(empty, 0, 0, 1, 2);
            import_palette_->setEnabled(false);
            return;
        }
        int index = 0;
        for (const LegendRow& entry : entries) {
            auto* row_widget = new QWidget(legend_container_);
            auto* row_layout = new QHBoxLayout(row_widget);
            row_layout->setContentsMargins(0, 0, 0, 0);
            row_layout->setSpacing(3);
            auto* color_button = new QToolButton(row_widget);
            color_button->setObjectName(QStringLiteral("seed47_color_%1").arg(entry.code));
            color_button->setFixedSize(24, 20);
            color_button->setCursor(Qt::PointingHandCursor);
            auto* code_label = new QLabel(QString::number(entry.code), row_widget);
            code_label->setMinimumWidth(34);
            code_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            auto* name_edit = new QLineEdit(row_widget);
            name_edit->setObjectName(QStringLiteral("seed47_legend_name_%1").arg(entry.code));
            name_edit->setPlaceholderText(tr("填写地类名称"));
            name_edit->setAccessibleName(tr("编码 %1 的地类名称").arg(entry.code));
            name_edit->setText(entry.name);
            name_edit->setClearButtonEnabled(true);
            row_layout->addWidget(color_button);
            row_layout->addWidget(code_label);
            row_layout->addWidget(name_edit, 1);
            legend_grid_->addWidget(row_widget, index / 2, index % 2);

            LegendRow row;
            row.code = entry.code;
            row.name = entry.name;
            row.color = entry.color;
            row.name_edit = name_edit;
            row.color_button = color_button;
            legend_rows_.push_back(row);
            UpdateLegendColorButton(&legend_rows_.last());
            connect(name_edit, &QLineEdit::textChanged, this, [this] { NotifyChanged(); });
            connect(color_button, &QToolButton::clicked, this,
                [this, code = entry.code] { ChooseLegendColor(code); });
            ++index;
        }
        import_palette_->setEnabled(true);
    }

    void SetLegendFromStored(const QString& text, const QJsonObject& colors) {
        QVector<LegendRow> rows;
        QStringList lines = text.split('\n');
        if (lines.size() == 1 && lines.first().isEmpty()) {
            lines.clear();
        }
        for (const QString& line : lines) {
            const int separator = line.indexOf('=');
            if (separator < 0) {
                continue;
            }
            bool ok = false;
            const qint64 code = line.left(separator).trimmed().toLongLong(&ok);
            if (!ok) {
                continue;
            }
            LegendRow row;
            row.code = code;
            row.name = line.mid(separator + 1).trimmed();
            const QString color_text = colors.value(QString::number(code)).toString();
            row.color = QColor(color_text);
            if (!row.color.isValid()) {
                row.color = TemporaryPaletteColor(code);
            }
            rows.push_back(row);
        }
        SetLegendEntries(rows);
    }

    static QMap<int, QColor> ClassPalette(const QVector<LegendRow>& rows) {
        QMap<int, QColor> palette;
        for (const LegendRow& row : rows) {
            if (row.code >= std::numeric_limits<int>::min()
                && row.code <= std::numeric_limits<int>::max()) {
                palette.insert(static_cast<int>(row.code), row.color);
            }
        }
        return palette;
    }

    void ApplyPaletteToMap() {
        if (!classification_reader_ || !classification_reader_->IsOpen()) {
            return;
        }
        const QMap<int, QColor> palette = ClassPalette(legend_rows_);
        const sampling::OperationResult applied =
            classification_reader_->ApplyClassPalette(palette);
        if (!applied.ok) {
            SetStatus(tr("无法应用分类图配色：%1").arg(applied.message),
                UiTheme::FeedbackState::kError);
            return;
        }
        QString map_error;
        if (map_ != nullptr
            && !map_->UpdateRasterLayerImage(classification_reader_->display_data(), &map_error)) {
            SetStatus(tr("分类图配色更新失败：%1").arg(map_error),
                UiTheme::FeedbackState::kError);
        }
    }

    void ChooseLegendColor(qint64 code) {
        for (LegendRow& row : legend_rows_) {
            if (row.code != code) {
                continue;
            }
            const QColor chosen = QColorDialog::getColor(row.color, this, tr("选择地类颜色"));
            if (!chosen.isValid()) {
                return;
            }
            row.color = chosen;
            UpdateLegendColorButton(&row);
            palette_source_ = QStringLiteral("custom");
            palette_status_->setText(PaletteSourceLabel(palette_source_));
            StoreProductPalette();
            ApplyPaletteToMap();
            NotifyChanged();
            return;
        }
    }

    QMap<qint64, QColor> LoadProductPalette(const QString& fingerprint) const {
        QMap<qint64, QColor> colors;
        if (fingerprint.isEmpty()) {
            return colors;
        }
        QSettings settings(QSettings::IniFormat, QSettings::UserScope,
            QStringLiteral("RSV"), QStringLiteral("RemoteSamplingValidator"));
        const QString text = settings.value(
            QStringLiteral("Seed47/Palettes/") + fingerprint).toString();
        if (text.isEmpty()) {
            return colors;
        }
        const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8());
        const QJsonObject object = document.object();
        for (auto it = object.begin(); it != object.end(); ++it) {
            bool ok = false;
            const qint64 code = it.key().toLongLong(&ok);
            QColor color(it.value().toString());
            if (ok && color.isValid()) {
                colors.insert(code, color);
            }
        }
        return colors;
    }

    void StoreProductPalette() {
        if (product_fingerprint_.isEmpty() || legend_rows_.isEmpty()) {
            return;
        }
        QSettings settings(QSettings::IniFormat, QSettings::UserScope,
            QStringLiteral("RSV"), QStringLiteral("RemoteSamplingValidator"));
        settings.setValue(QStringLiteral("Seed47/Palettes/") + product_fingerprint_,
            QString::fromUtf8(QJsonDocument(LegendColorsJson()).toJson(QJsonDocument::Compact)));
        settings.sync();
    }

    static bool ParsePaletteColor(const QJsonValue& value, QColor* color) {
        if (value.isString()) {
            *color = QColor(value.toString());
            return color->isValid();
        }
        if (value.isArray()) {
            const QJsonArray array = value.toArray();
            if ((array.size() == 3 || array.size() == 4)
                && array.at(0).isDouble() && array.at(1).isDouble() && array.at(2).isDouble()) {
                *color = QColor(array.at(0).toInt(), array.at(1).toInt(), array.at(2).toInt(),
                    array.size() == 4 ? array.at(3).toInt() : 255);
                return color->isValid();
            }
        }
        return false;
    }

    bool ParsePaletteFile(const QByteArray& data, QMap<qint64, QColor>* colors,
        QMap<qint64, QString>* names, QString* error) const {
        QJsonParseError parse_error;
        const QJsonDocument document = QJsonDocument::fromJson(data, &parse_error);
        if (parse_error.error == QJsonParseError::NoError && (document.isObject() || document.isArray())) {
            if (document.isArray()) {
                for (const QJsonValue& value : document.array()) {
                    const QJsonObject item = value.toObject();
                    const QJsonValue code_value = item.value("code");
                    bool ok = false;
                    qint64 code = 0;
                    if (code_value.isDouble()) {
                        const double number = code_value.toDouble();
                        if (std::isfinite(number) && std::trunc(number) == number
                            && number >= static_cast<double>(std::numeric_limits<qint64>::min())
                            && number <= static_cast<double>(std::numeric_limits<qint64>::max())) {
                            code = static_cast<qint64>(number);
                            ok = true;
                        }
                    } else if (code_value.isString()) {
                        code = code_value.toString().trimmed().toLongLong(&ok);
                    }
                    QColor color;
                    if (ok && ParsePaletteColor(item.value("color"), &color)) {
                        (*colors)[code] = color;
                        if (item.value("name").isString()) {
                            (*names)[code] = item.value("name").toString().trimmed();
                        }
                    }
                }
            } else {
                const QJsonObject root = document.object();
                const QJsonObject color_object = root.value("colors").isObject()
                    ? root.value("colors").toObject() : root;
                const QJsonObject name_object = root.value("names").isObject()
                    ? root.value("names").toObject() : QJsonObject();
                for (auto it = color_object.begin(); it != color_object.end(); ++it) {
                    if (!root.value("colors").isObject() && it.key() == QStringLiteral("names")) {
                        continue;
                    }
                    bool ok = false;
                    const qint64 code = it.key().toLongLong(&ok);
                    QColor color;
                    if (!ok || !ParsePaletteColor(it.value(), &color)) {
                        continue;
                    }
                    (*colors)[code] = color;
                    if (name_object.value(it.key()).isString()) {
                        (*names)[code] = name_object.value(it.key()).toString().trimmed();
                    }
                }
            }
        } else {
            const QStringList lines = QString::fromUtf8(data).split('\n');
            for (const QString& raw_line : lines) {
                const QString line = raw_line.trimmed();
                if (line.isEmpty() || line.startsWith("//") || line.startsWith(";")
                    || line.startsWith('#')) {
                    continue;
                }
                QStringList fields = line.split(',');
                if (fields.size() < 2) {
                    fields = line.split('=');
                }
                if (fields.size() < 2) {
                    continue;
                }
                bool ok = false;
                const qint64 code = fields.at(0).trimmed().toLongLong(&ok);
                if (!ok) {
                    continue;
                }
                const QColor color(fields.at(1).trimmed());
                if (!color.isValid()) {
                    continue;
                }
                (*colors)[code] = color;
                if (fields.size() >= 3) {
                    (*names)[code] = fields.at(2).trimmed();
                }
            }
        }
        if (colors->isEmpty()) {
            *error = tr("配色文件中没有可识别的编码和颜色。");
            return false;
        }
        return true;
    }

    void ImportPalette() {
        if (legend_rows_.isEmpty()) {
            return;
        }
        const QString path = QFileDialog::getOpenFileName(this, tr("导入配色"),
            QString(), tr("配色文件 (*.json *.csv *.txt);;所有文件 (*.*)"));
        if (path.isEmpty()) {
            return;
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            SetStatus(tr("无法读取配色文件：%1").arg(file.errorString()),
                UiTheme::FeedbackState::kError);
            return;
        }
        QMap<qint64, QColor> colors;
        QMap<qint64, QString> names;
        QString error;
        if (!ParsePaletteFile(file.readAll(), &colors, &names, &error)) {
            SetStatus(error, UiTheme::FeedbackState::kError);
            return;
        }
        int applied = 0;
        for (LegendRow& row : legend_rows_) {
            if (!colors.contains(row.code)) {
                continue;
            }
            row.color = colors.value(row.code);
            if (names.contains(row.code) && !names.value(row.code).isEmpty()) {
                row.name = names.value(row.code);
                if (row.name_edit != nullptr) {
                    row.name_edit->setText(row.name);
                }
            }
            UpdateLegendColorButton(&row);
            ++applied;
        }
        if (applied == 0) {
            SetStatus(tr("配色文件中的编码与当前产品图例不匹配。"),
                UiTheme::FeedbackState::kError);
            return;
        }
        palette_source_ = QStringLiteral("custom");
        palette_status_->setText(PaletteSourceLabel(palette_source_));
        StoreProductPalette();
        ApplyPaletteToMap();
        NotifyChanged();
        SetStatus(tr("已导入 %1 个地类的配色。").arg(applied),
            UiTheme::FeedbackState::kSuccess);
    }

    void ClearProductPreview() {
        classification_reader_.reset();
        loaded_product_.clear();
        legend_product_.clear();
        preview_fingerprints_ = {};
        product_fingerprint_.clear();
        palette_source_.clear();
        class_counts_.clear();
        loaded_valid_pixel_count_ = 0;
        SetLegendEntries({});
        palette_status_->setText(tr("导入分类图后自动识别有效编码"));
        map_->ClearAllLayers();
        UpdateSelectedPoint(-1);
        points_visible_->setEnabled(false);
    }

    // Keep the current task locked until the worker has released all borrowed data.
    bool RunInputCheck(const QString& message, const std::function<QString()>& check) {
        scanning_ = true;
        scan_cancelled_ = false;
        product_load_timer_->stop();
        RefreshButtons();
        SetStatus(message);
        QString error;
        QEventLoop loop;
        std::unique_ptr<QThread> worker(QThread::create([&] {
            try {
                error = check();
            } catch (const std::exception& e) {
                error = tr("分类图检查失败：%1").arg(QString::fromUtf8(e.what()));
            }
        }));
        connect(worker.get(), &QThread::finished, &loop, &QEventLoop::quit, Qt::QueuedConnection);
        worker->start();
        loop.exec();
        worker->wait();
        scanning_ = false;
        RefreshButtons();
        if (scan_cancelled_) {
            SetStatus(tr("已取消分类图检查。"));
            return false;
        }
        if (!error.isEmpty()) {
            SetStatus(error, UiTheme::FeedbackState::kError);
            return false;
        }
        return true;
    }

    bool MatchesPreview(const QJsonObject& fingerprints) const {
        if (preview_fingerprints_.isEmpty()) return false;
        for (auto it = preview_fingerprints_.begin(); it != preview_fingerprints_.end(); ++it) {
            if (it.value() != fingerprints.value(it.key())) return false;
        }
        return true;
    }

    bool LoadProductPreview(bool preserve_legend) {
        const QString path = ReadableTiff(product_);
        if (path.isEmpty()) {
            SetStatus(tr("请选择可读取的分类图（GeoTIFF）。"), UiTheme::FeedbackState::kError);
            return false;
        }
        const QJsonObject input{{"product_tiff", path}};
        QJsonObject fingerprints;
        QMap<int, qint64> counts;
        std::unique_ptr<sampling::RasterReader> next;
        const bool loaded = RunInputCheck(tr("正在检查分类图、掩膜和有效地类编码…"), [&]() -> QString {
            fingerprints = FingerprintInputs(input, {}, &scan_cancelled_);
            if (scan_cancelled_) return {};
            for (const InputFile& file : InputFiles(input)) {
                if (fingerprints.value(file.path).toString().isEmpty()
                    && (!file.optional || QFileInfo::exists(file.path))) {
                    return tr("无法读取分类图或附属文件：%1").arg(file.path);
                }
            }
            if (path == loaded_product_ && fingerprints == preview_fingerprints_) return {};
            next = std::make_unique<sampling::RasterReader>();
            const auto opened = next->Open(path);
            if (!opened.ok) return tr("无法读取分类图：%1").arg(opened.message);
            if (next->info().band_count != 1) return tr("分类图必须是单波段 GeoTIFF。");
            const auto scanned = next->CollectClassCounts(&counts, kMaxSeed47Budget, &scan_cancelled_);
            if (!scanned.ok) return tr("无法识别分类编码：%1").arg(scanned.message);
            if (counts.isEmpty()) return tr("分类图中没有有效地类像元。");
            if (FingerprintInputs(input, {}, &scan_cancelled_) != fingerprints) {
                return tr("扫描过程中分类图或附属文件发生变化，请重新选择。");
            }
            return {};
        });
        if (!loaded) {
            if (!preserve_legend && !scan_cancelled_ && !MatchesPreview(fingerprints)) ClearProductPreview();
            return false;
        }
        if (!next) {
            SetStatus(tr("已识别 %1 个有效地类编码。").arg(class_counts_.size()));
            return true;
        }
        const QString fingerprint = fingerprints.value(path).toString();
        preserve_legend = preserve_legend && !legend_rows_.isEmpty();
        const QJsonObject previous = state_.value("form_fingerprints").toObject();
        for (auto it = fingerprints.begin(); it != fingerprints.end(); ++it) {
            if (previous.contains(it.key()) && previous.value(it.key()) != it.value()) preserve_legend = false;
        }
        const QJsonObject run = PublishedRun(state_);
        const QJsonObject request = run.value("request").toObject();
        const QJsonObject saved_files = run.value("input_fingerprints").toObject();
        bool returning = request.value("product_tiff").toString() == path;
        for (auto it = fingerprints.begin(); returning && it != fingerprints.end(); ++it) {
            returning = saved_files.value(it.key()) == it.value();
        }

        // Historical projects can list unused categories and define their own order.
        QVector<LegendRow> rows;
        QMap<qint64, int> restored;
        if (preserve_legend) {
            for (const LegendRow& row : legend_rows_) {
                restored.insert(row.code, rows.size());
                rows.append(LegendRow{row.code, row.name_edit->text().trimmed(), row.color});
            }
        } else if (returning) {
            for (const auto& value : request.value("legend").toArray()) {
                const auto item = value.toObject();
                const auto code = static_cast<qint64>(item.value("code").toDouble());
                restored.insert(code, rows.size());
                rows.append(LegendRow{code, item.value("name").toString(), TemporaryPaletteColor(code)});
            }
        }
        const QMap<int, QColor> embedded = next->EmbeddedClassColors();
        const QMap<qint64, QColor> saved = LoadProductPalette(fingerprint);
        const QList<int> code_values = counts.keys();
        bool embedded_complete = true;
        bool saved_complete = true;
        bool any_embedded = false;
        for (int code : code_values) {
            if (embedded.value(code).isValid()) any_embedded = true;
            else embedded_complete = false;
            if (!saved.contains(code)) saved_complete = false;
        }

        const bool keep_colors = preserve_legend && !palette_source_.isEmpty();
        QString source = keep_colors ? palette_source_
            : embedded_complete ? QStringLiteral("embedded")
            : saved_complete ? QStringLiteral("saved")
            : any_embedded ? QStringLiteral("mixed") : QStringLiteral("temporary");
        for (int code : code_values) {
            const int index = restored.value(code, -1);
            if (keep_colors && index >= 0) continue;
            const QColor color = !embedded_complete && saved_complete ? saved.value(code)
                : embedded.value(code).isValid() ? embedded.value(code) : TemporaryPaletteColor(code);
            if (index >= 0) {
                rows[index].color = color;
            } else {
                if (keep_colors) source = QStringLiteral("mixed");
                rows.append(LegendRow{code, {}, color});
            }
        }

        const auto applied = next->ApplyClassPalette(ClassPalette(rows));
        QString map_error;
        if (!applied.ok || !map_->SetRasterLayer(next->display_data(), &map_error)) {
            SetStatus(tr("分类图预览失败：%1").arg(applied.ok ? map_error : applied.message),
                UiTheme::FeedbackState::kError);
            return false;
        }
        classification_reader_ = std::move(next);
        loaded_product_ = path;
        product_fingerprint_ = fingerprint;
        class_counts_ = counts;
        loaded_valid_pixel_count_ = 0;
        for (qint64 count : counts) {
            loaded_valid_pixel_count_ += count;
        }
        palette_source_ = source;
        legend_product_ = path;
        preview_fingerprints_ = fingerprints;
        SetLegendEntries(rows);
        palette_status_->setText(PaletteSourceLabel(palette_source_));
        if (!restoring_) DisplayPublishedPoints();
        RefreshButtons();
        SetStatus(tr("已识别 %1 个有效地类编码。").arg(counts.size()),
            UiTheme::FeedbackState::kSuccess);
        if (!restoring_) NotifyChanged();
        return true;
    }

    void ResetReviewAndReport() {
        const QJsonObject initial{{"status", "not_started"}};
        state_.insert("review", initial);
        state_.insert("report", initial);
        RefreshReviewSummary();
    }

    void NotifyChanged() {
        if (!restoring_) {
            changed_();
            RefreshButtons();
        }
    }

    QJsonObject LastRun() const {
        return state_.value("runs").toArray().last().toObject();
    }

    void ReplaceLastRun(const QJsonObject& run) {
        QJsonArray runs = state_.value("runs").toArray();
        runs.replace(runs.size() - 1, run);
        state_.insert("runs", runs);
        NotifyChanged();
    }

    void FinishRun(const QString& status, const QString& message, const QJsonValue& run_id = {}) {
        QJsonObject run = LastRun();
        run.insert("status", status);
        run.insert("finished_at", NowUtc());
        run.insert("message", message);
        if (run_id.isString()) {
            run.insert("run_id", run_id);
        }
        ReplaceLastRun(run);
    }

    void FinishRunById(const QString& run_id, const QString& status, const QString& message) {
        QJsonArray runs = state_.value("runs").toArray();
        for (int index = runs.size() - 1; index >= 0; --index) {
            QJsonObject run = runs.at(index).toObject();
            if (run.value("run_id").toString() != run_id) {
                continue;
            }
            run.insert("status", status);
            run.insert("finished_at", NowUtc());
            run.insert("message", message);
            runs.replace(index, run);
            state_.insert("runs", runs);
            NotifyChanged();
            return;
        }
        FinishRun(status, message, run_id);
    }

    void HandleFinished(sampling::Seed47Process::Outcome outcome, const QString& message) {
        const bool from_page = owns_run_;
        owns_run_ = false;
        RefreshButtons();
        if (!from_page) {
            return;
        }

        using Outcome = sampling::Seed47Process::Outcome;
        if (outcome == Outcome::Cancelled) {
            const QString cancelled = tr("抽样已取消。");
            FinishRun("cancelled", cancelled);
            SetStatus(cancelled);
            return;
        }
        if (outcome == Outcome::Failed) {
            FinishRun("failed", message);
            // The full process diagnostic is already recorded in the run log.
            SetStatus(message.section('\n', 0, 0), UiTheme::FeedbackState::kError);
            return;
        }

        const QJsonObject run = LastRun();
        const QJsonObject request = run.value("request").toObject();
        const QJsonObject result = process_->LastResult();
        QHash<QString, QString> checked;
        const QStringList issues = CheckInputs(request, run.value("input_fingerprints").toObject(),
            &checked, false).messages;
        QVector<sampling::Sample> samples;
        if (!issues.isEmpty() || !ResultSamples(result, &samples)) {
            const QString error = issues.isEmpty()
                ? tr("结果的像元中心超出地图可显示范围。") : issues.join('\n');
            FinishRun("failed", error, result.value("run_id"));
            SetStatus(error, UiTheme::FeedbackState::kError);
            return;
        }

        QJsonObject review_parameters{
            {"t_low", request.value("t_low")},
            {"t_review", request.value("t_review")},
            {"review_mode", request.value("review_mode")},
        };
        if (request.value("review_mode").toString() == "random") {
            review_parameters.insert("review_ratios", request.value("review_ratios"));
        }
        const QString result_parent = QFileInfo(process_->LastResultPath()).absolutePath();
        if (result_parent.isEmpty()) {
            FinishRun("failed", tr("无法确定本次运行目录。"), result.value("run_id"));
            SetStatus(tr("无法确定本次运行目录，样点未保存。"), UiTheme::FeedbackState::kError);
            return;
        }
        // Only a validated new sample may supersede an earlier retryable sample.
        state_.insert("pending", QJsonObject{
            {"result", result},
            {"run_id", result.value("run_id")},
            {"review_parameters", review_parameters},
            {"target", QDir(result_parent).filePath("sample_package.zip")},
        });
        QJsonObject pending_run = run;
        pending_run.insert("status", "running");
        pending_run.insert("run_id", result.value("run_id"));
        pending_run.insert("stage", "packaging");
        pending_run.remove("finished_at");
        pending_run.remove("message");
        ReplaceLastRun(pending_run);
        SetStatus(tr("评估样点已生成，正在自动生成解译包…"), UiTheme::FeedbackState::kNone);
        progress_->setValue(92);
        RefreshButtons();
        StartPackaging(true);
    }

    static QLineEdit* AddField(QFormLayout* form, const QString& label, const char* object_name) {
        auto* field = new QLineEdit();
        field->setObjectName(QString::fromLatin1(object_name));
        form->addRow(label, field);
        return field;
    }

    static QDoubleSpinBox* AddPercentField(
        QFormLayout* form, const QString& label, const char* object_name) {
        auto* row = new QWidget(form->parentWidget());
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* field = new QDoubleSpinBox(row);
        field->setObjectName(QString::fromLatin1(object_name));
        field->setRange(0.0, 100.0);
        field->setDecimals(2);
        field->setSuffix(QStringLiteral("%"));
        field->setSingleStep(1.0);
        field->setAccelerated(true);
        layout->addWidget(field, 1);
        form->addRow(label, row);
        return field;
    }

    QLineEdit* AddPath(QFormLayout* form, const QString& label, const char* object_name, bool folder) {
        const QString title = label.at(0).isDigit() ? tr("选择 %1").arg(label) : tr("选择%1").arg(label);
        auto* row = new QWidget();
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* field = new QLineEdit(row);
        field->setObjectName(QString::fromLatin1(object_name));
        row->setFocusProxy(field);
        auto* browse = new QPushButton(tr("浏览…"), row);
        field->setAccessibleName(label);
        browse->setAccessibleName(title);
        browse->setToolTip(title);
        connect(field, &QLineEdit::textChanged, browse, [browse, title](const QString& path) {
            browse->setToolTip(path.isEmpty() ? title : title + "\n" + QDir::toNativeSeparators(path));
        });
        layout->addWidget(field, 1);
        layout->addWidget(browse);
        form->addRow(label, row);

        connect(browse, &QPushButton::clicked, this, [this, field, title, folder] {
            if (!field->isEnabled()) return;
            const QString path = folder
                ? QFileDialog::getExistingDirectory(this, title, field->text())
                : QFileDialog::getOpenFileName(this, title, field->text(), tr("GeoTIFF (*.tif *.tiff)"));
            if (field->isEnabled() && !path.isEmpty()) {
                field->setText(QDir::toNativeSeparators(path));
                if (field == product_ && product_load_timer_ != nullptr) {
                    product_load_timer_->start();
                }
            }
        });
        return field;
    }

    bool MatchesSamplingForm(const QJsonObject& saved) {
        QScopedValueRollback<bool> comparing(comparing_, true);
        const QString operation = saved.value("operation").toString();
        if (operation != "sample_local" && operation != "sample_gee") {
            return false;
        }
        const QString product = ReadableTiff(product_);
        const QFileInfo product_info(saved.value("product_tiff").toString());
        if (product.isEmpty() || QFileInfo(product) != product_info) {
            return false;
        }
        const QFileInfo model_info(model_dir_->text().trimmed());
        if (!model_info.isDir()
            || QFileInfo(model_info.absoluteFilePath())
                != QFileInfo(saved.value("model_dir").toString())) {
            return false;
        }
        bool year_ok = false;
        const int year = year_->text().trimmed().toInt(&year_ok);
        if (!year_ok || year != saved.value("year").toInt()) {
            return false;
        }
        bool seed_ok = false;
        const qint64 seed = seed_->text().trimmed().toLongLong(&seed_ok);
        if (!seed_ok || seed != static_cast<qint64>(saved.value("seed").toDouble())) {
            return false;
        }
        bool budget_ok = false;
        const int budget = budget_->text().trimmed().toInt(&budget_ok);
        if (!budget_ok || budget != saved.value("budget").toInt()) {
            return false;
        }
        QJsonArray codes;
        QJsonArray legend;
        const QJsonArray saved_codes = saved.value("legend_codes").toArray();
        const QJsonArray saved_legend = saved.value("legend").toArray();
        if (!ReadLegend(&codes, &legend, true) || codes.size() != saved_codes.size()
            || legend.size() != saved_legend.size()) {
            return false;
        }
        if (codes != saved_codes || legend != saved_legend) {
            for (int i = 0; i < codes.size(); ++i) {
                if (!saved_codes.contains(codes.at(i)) || !saved_legend.contains(legend.at(i))) {
                    return false;
                }
            }
        }
        if (operation == "sample_local") {
            return ReadableTiff(spectral_) == QFileInfo(saved.value("spectral_tiff").toString()).absoluteFilePath();
        }
        return gee_project_->text().trimmed() == saved.value("gee_project").toString();
    }

    bool MatchesPlan(const QJsonObject& plan) {
        QScopedValueRollback<bool> comparing(comparing_, true);
        QJsonObject parameters;
        return ReadReviewParameters(&parameters, mode_->currentData().toString())
            && parameters == plan.value("parameters").toObject();
    }

    void RefreshButtons() {
        const bool running = process_ != nullptr && process_->IsRunning();
        const bool available = !running && !IsBusy();
        const bool has_pending = state_.contains("pending");
        const bool editable = available;
        product_->parentWidget()->setEnabled(editable);
        year_->setEnabled(editable);
        gee_project_->setEnabled(editable);
        budget_->setEnabled(editable);
        low_->setEnabled(editable);
        review_->setEnabled(editable);
        low_ratio_->setEnabled(editable);
        medium_ratio_->setEnabled(editable);
        legend_container_->setEnabled(editable);
        start_->setEnabled(process_ != nullptr && available);
        cancel_->setEnabled((scanning_ && !scan_cancelled_) || (running && owns_run_)
            || (active_review_ && active_review_->publish_pending));
        const auto request = PublishedRun(state_).value("request").toObject();
        const auto review = state_.value("review").toObject();
        const auto plan = review.value("plan").toObject();
        const bool matches = !request.isEmpty() && MatchesSamplingForm(request);
        const bool same_plan = !plan.isEmpty() && MatchesPlan(plan);
        export_->setEnabled(available && (has_pending || matches));
        retry_packaging_->setVisible(has_pending);
        retry_packaging_->setEnabled(available && has_pending);
        open_package_->setEnabled(available
            && IsPackagePath(review.value("last_export_path").toString()));
        import_->setEnabled(available && matches && same_plan && !has_pending);
        report_->setEnabled(import_->isEnabled() && review.value("status") == QJsonValue("interpreted")
            && review.contains("interpretation"));
        import_palette_->setEnabled(available && !legend_rows_.isEmpty());
        points_visible_->setEnabled(map_ != nullptr
            && map_->HasLayer(MapLayerType::kSamplePoints) && !running);
        if (!request.isEmpty()) {
            const auto result = state_.value("published_result").toObject();
            QString text = tr("%1 年 · %2 个样点 · %3 个原抽样层")
                .arg(request.value("year").toInt()).arg(result.value("points").toArray().size())
                .arg(result.value("layers").toArray().size());
            if (has_pending) {
                const QJsonObject pending_result = state_.value("pending").toObject()
                    .value("result").toObject();
                text += tr("\n本次已生成 %1 个样点，解译包尚未完成。")
                    .arg(pending_result.value("points").toArray().size());
            }
            if (!matches || published_files_changed_) {
                text += tr("\n输入已变化，历史成果仍保留，地图优先显示当前分类图。");
            } else if (!plan.isEmpty() && !same_plan) {
                text += tr("\n核验设置已修改，解译和报告仍对应上次导出的名单。");
            }
            summary_->setText(text);
            summary_->show();
            summary_->setToolTip(tr("分类图：%1\n年份：%2")
                .arg(request.value("product_tiff").toString())
                .arg(request.value("year").toInt()));
            UiTheme::SetFeedbackState(summary_, !matches || published_files_changed_ || (!plan.isEmpty() && !same_plan)
                ? UiTheme::FeedbackState::kWarning : UiTheme::FeedbackState::kNone);
        } else if (has_pending) {
            const QJsonObject pending_result = state_.value("pending").toObject()
                .value("result").toObject();
            summary_->setText(tr("本次已生成 %1 个样点，解译包尚未完成。")
                .arg(pending_result.value("points").toArray().size()));
            summary_->setToolTip({});
            summary_->show();
            UiTheme::SetFeedbackState(summary_, UiTheme::FeedbackState::kWarning);
        } else {
            summary_->hide();
        }
        if (busy_changed && was_busy_ != IsBusy()) {
            was_busy_ = IsBusy();
            busy_changed();
        }
    }

    bool ConfirmReplacement(bool sampling) {
        const auto review = state_.value("review").toObject();
        QStringList replaced;
        if (sampling && state_.contains("published_result")) replaced << tr("评估样点");
        if (sampling && state_.contains("pending")) replaced << tr("待打包样点（新样点通过校验后替换）");
        if (review.contains("plan")) replaced << tr("核验名单");
        if (review.contains("interpretation")) replaced << tr("解译结果");
        if (state_.value("report").toObject().value("status") == QJsonValue("generated")) replaced << tr("精度报告状态");
        if (replaced.isEmpty()) return true;
        QMessageBox box(QMessageBox::Warning, tr("确认替换评估成果"),
            tr("成功后将替换工程中的%1。取消或失败会保留原成果。\n%2")
                .arg(replaced.join(tr("、")), sampling
                    ? tr("已保存的 Excel、ZIP 和 HTML 文件不受影响。")
                    : tr("仅会写入随后选择的 ZIP 文件，已有 Excel 和 HTML 文件不受影响。")),
            QMessageBox::Yes | QMessageBox::Cancel, this);
        box.button(QMessageBox::Yes)->setText(tr("继续"));
        box.button(QMessageBox::Cancel)->setText(tr("取消"));
        box.setDefaultButton(QMessageBox::Cancel);
        return box.exec() == QMessageBox::Yes;
    }

    void SetStatus(const QString& message, UiTheme::FeedbackState state = UiTheme::FeedbackState::kNone) {
        QStringList lines = reference_warnings_;
        if (!message.isEmpty()) {
            lines.prepend(message);
        }
        const QString detail = lines.join('\n');
        status_->setText(detail.section('\n', 0, 2));
        status_->setToolTip(detail.contains('\n')
            ? "<pre>" + detail.toHtmlEscaped() + "</pre>" : QString());
        if (!reference_warnings_.isEmpty() && state != UiTheme::FeedbackState::kError) {
            state = UiTheme::FeedbackState::kWarning;
        }
        UiTheme::SetFeedbackState(status_, state);
    }

    bool Invalid(QWidget* field, const QString& message) {
        if (comparing_) return false;
        progress_->setValue(0);
        SetStatus(message, UiTheme::FeedbackState::kError);
        field->setFocus();
        return false;
    }

    bool ReadLegend(QJsonArray* codes, QJsonArray* legend, bool matching_history = false) {
        if (legend_rows_.isEmpty()) {
            return Invalid(legend_container_, tr("请先导入分类图并补全产品图例。"));
        }
        QSet<qint64> used_codes;
        QSet<QString> used_names;
        for (int i = 0; i < legend_rows_.size(); ++i) {
            const LegendRow& row = legend_rows_.at(i);
            const QString name = row.name_edit == nullptr
                ? row.name.trimmed() : row.name_edit->text().trimmed();
            QWidget* field = row.name_edit == nullptr
                ? static_cast<QWidget*>(legend_container_) : row.name_edit;
            if (row.code < -kMaxSeed47JsonInteger || row.code > kMaxSeed47JsonInteger) {
                return Invalid(field, tr("图例第 %1 行的类别编码超出范围。").arg(i + 1));
            }
            if (name.isEmpty()) {
                return Invalid(field, tr("请填写图例第 %1 行（编码 %2）的地类名称。")
                    .arg(i + 1).arg(row.code));
            }
            if (used_codes.contains(row.code)) {
                return Invalid(field, tr("图例第 %1 行的类别编码 %2 重复。").arg(i + 1).arg(row.code));
            }
            if (!matching_history && used_names.contains(name)) {
                return Invalid(field, tr("图例第 %1 行的类别名称“%2”重复，名称须唯一。")
                    .arg(i + 1).arg(name));
            }
            used_codes.insert(row.code);
            used_names.insert(name);
            codes->append(QJsonValue(row.code));
            legend->append(QJsonObject{{"code", QJsonValue(row.code)}, {"name", name}});
        }
        return true;
    }

    bool ReadRequest(QJsonObject* request, bool include_review = true) {
        const QString product = ReadableTiff(product_);
        if (product.isEmpty()) {
            return Invalid(product_, tr("请选择可读取的分类图（GeoTIFF）。"));
        }
        if (loaded_product_.isEmpty() || QFileInfo(product) != QFileInfo(loaded_product_)) {
            if (!comparing_) {
                SetStatus(tr("分类图正在识别编码和图例，请稍候再试。"),
                    UiTheme::FeedbackState::kWarning);
            }
            return false;
        }
        // The hidden form fields describe the previous run until a new package is published.
        const QFileInfo model_dir(DefaultModelDirectory());
        if (!model_dir.isDir()
            || !QFileInfo(QDir(model_dir.absoluteFilePath()).filePath("manifest.json")).isFile()) {
            if (!comparing_) {
                SetStatus(tr("评估模型文件缺失或损坏，请修复或重新安装程序包。"),
                    UiTheme::FeedbackState::kError);
            }
            return false;
        }
        const QString year_text = year_->text().trimmed();
        bool year_ok = false;
        const int year = year_text.toInt(&year_ok);
        if (!year_ok || year <= 0 || year > 9998
            || year_text != QString::number(year).rightJustified(4, '0')
            || year_text.size() != 4) {
            return Invalid(year_, tr("请输入四位产品年份。"));
        }
        const QString gee_project = gee_project_->text().trimmed();
        if (gee_project.isEmpty()) {
            return Invalid(gee_project_, tr("请输入 Google Earth Engine 项目 ID。"));
        }

        QJsonArray codes;
        QJsonArray legend;
        if (!ReadLegend(&codes, &legend)) {
            return false;
        }

        bool budget_ok = false;
        const int budget = budget_->text().trimmed().toInt(&budget_ok);
        if (!budget_ok || budget < 1 || budget > kMaxSeed47Budget) {
            return Invalid(budget_, tr("目标样点数须为 1 至 %1 之间的整数。").arg(kMaxSeed47Budget));
        }
        if (loaded_valid_pixel_count_ > 0 && budget > loaded_valid_pixel_count_) {
            return Invalid(budget_, tr("目标样点数不能超过有效像元数 %1。")
                .arg(loaded_valid_pixel_count_));
        }
        if (!class_counts_.isEmpty() && budget < class_counts_.size()) {
            return Invalid(budget_, tr("目标样点数不能少于有效地类数 %1，并须覆盖所有非空抽样层。")
                .arg(class_counts_.size()));
        }

        if (include_review && !ReadReviewParameters(request, QStringLiteral("random"), true)) {
            return false;
        }
        request->insert("protocol_version", 1);
        request->insert("operation", "sample_gee");
        request->insert("job_id", job_id_);
        request->insert("product_tiff", product);
        request->insert("model_dir", model_dir.absoluteFilePath());
        request->insert("year", year);
        request->insert("legend_codes", codes);
        request->insert("legend", legend);
        request->insert("seed", kFixedSeed47Seed);
        request->insert("budget", budget);
        request->insert("gee_project", gee_project);
        return true;
    }

    bool ReadReviewParameters(QJsonObject* parameters, const QString& review_mode, bool new_sampling = false) {
        double t_low = 0.0;
        double t_review = 0.0;
        if (!ParseRatio(low_, &t_low)) {
            return Invalid(low_, tr("低风险上限须在 0 到 1 之间。"));
        }
        if (!ParseRatio(review_, &t_review) || t_low >= t_review) {
            return Invalid(review_, tr("中风险上限须大于低风险上限，且不大于 1。"));
        }
        if (review_mode != "full" && review_mode != "random") {
            return Invalid(mode_, tr("核验方式无效。"));
        }
        *parameters = QJsonObject{{"t_low", t_low}, {"t_review", t_review}, {"review_mode", review_mode}};
        if (review_mode == "random") {
            const double low_ratio = new_sampling ? ReviewFraction(low_ratio_) : RatioText(low_ratio_).toDouble();
            const double medium_ratio = new_sampling ? ReviewFraction(medium_ratio_) : RatioText(medium_ratio_).toDouble();
            parameters->insert("review_ratios", QJsonObject{{"low", low_ratio}, {"medium", medium_ratio}});
        }
        return true;
    }


    QString ReportInputsId() const {
        const QJsonObject review = state_.value("review").toObject();
        const QJsonArray inputs{state_.value("published_result"), PublishedRun(state_),
            review.value("plan"), review.value("interpretation")};
        return QString::fromLatin1(QCryptographicHash::hash(
            QJsonDocument(inputs).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
    }

    void RefreshReviewSummary() {
        const QJsonObject review = state_.value("review").toObject();
        const QJsonObject plan = review.value("plan").toObject();
        const QJsonObject report = state_.value("report").toObject();
        const bool interpreted = review.value("status").toString() == "interpreted";
        const bool generated = interpreted && report.value("status").toString() == "generated"
            && report.value("inputs_id").toString() == ReportInputsId();
        report_status_->setText(generated ? tr("报告已生成") : interpreted ? tr("可生成报告") : tr("等待导入解译结果"));
        if (plan.isEmpty()) {
            review_summary_->hide();
            package_label_->hide();
            return;
        }
        QHash<QString, int> counts;
        int required = 0;
        for (const QJsonValue& value : plan.value("cells").toArray()) {
            const QJsonObject cell = value.toObject();
            counts[cell.value("review_group").toString()] += cell.value("m").toInt();
            required += cell.value("k").toInt();
        }
        const int total = plan.value("points").toArray().size();
        QString summary = tr("总点数 %1；低风险 %2 点；中风险 %3 点；高风险 %4 点；必填 %5 点")
            .arg(total).arg(counts.value("low")).arg(counts.value("medium"))
            .arg(counts.value("high")).arg(required);
        const QJsonObject interpretation = review.value("interpretation").toObject();
        if (!interpretation.isEmpty()) {
            summary += tr("\n已回填 %1/%2 点（%3）").arg(interpretation.value("labelled").toInt())
                .arg(plan.value("points").toArray().size())
                .arg(interpretation.value("mode").toString() == "full" ? tr("全量核验") : tr("分层随机核验名单"));
        }
        if (plan.value("parameters").toObject().value("review_mode").toString() == "full") {
            summary += tr("\n当前名单为全量核验。界面上的核验比例仅用于重新抽样。");
        }
        review_summary_->setText(summary);
        review_summary_->show();
        const QString package = review.value("last_export_path").toString();
        if (package.isEmpty()) {
            package_label_->hide();
        } else {
            package_label_->setText(tr("解译包：%1").arg(QDir::toNativeSeparators(package)));
            package_label_->show();
        }
    }

    enum class ReviewOperation { Export, Import, Accuracy };
    enum class PackageMode { SaveAs, Automatic, Retry };

    struct ReviewJob {
        QTemporaryDir directory{QDir::temp().filePath("seed47-review-XXXXXX")};
        ReviewOperation operation = ReviewOperation::Export;
        QString path;
        QString run_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        QJsonObject parameters;
        QJsonObject sample_result;
        QJsonObject sampling_request;
        QJsonObject input_fingerprints;
        bool publish_pending = false;
        PackageMode package_mode = PackageMode::SaveAs;
        bool overwrite_confirmed = false;
        QString report_inputs_id;
    };

    // A restored project may have moved. Never use its target as a write path.
    static QString RunPackagePath(const QJsonObject& pending) {
        const QString root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        const QString id = pending.value("run_id").toString();
        if (root.isEmpty() || QUuid(id).isNull() || QUuid(id).toString(QUuid::WithoutBraces) != id) {
            return {};
        }
        QDir directory(root);
        const QStringList parts{"seed47", "runs", id, "output"};
        for (const QString& part : parts) {
            const QFileInfo child(directory.filePath(part));
            if (!child.isDir() || child.isSymbolicLink() || child.isJunction()) return {};
            directory.setPath(child.absoluteFilePath());
        }
        const QString path = directory.filePath("sample_package.zip");
        const QFileInfo target(path);
        if (path != QDir::fromNativeSeparators(pending.value("target").toString())
            || target.isSymbolicLink() || target.isJunction() || (target.exists() && !target.isFile())) {
            return {};
        }
        return path;
    }

    void ExportReview() {
        const bool pending = state_.contains("pending");
        const QJsonObject pending_state = state_.value("pending").toObject();
        const QString mode = pending
            ? pending_state.value("review_parameters").toObject().value("review_mode").toString()
            : mode_->currentData().toString();
        QJsonObject parameters;
        if (!export_->isEnabled() || !ReadReviewParameters(&parameters, mode, pending)) {
            return;
        }
        if (!pending) {
            QJsonArray codes, legend;
            if (!ReadLegend(&codes, &legend)) return;
        }
        const QJsonObject review = state_.value("review").toObject();
        const auto plan = review.value("plan").toObject();
        if (!pending && !plan.isEmpty() && plan.value("parameters").toObject() != parameters
            && !ConfirmReplacement(false)) return;
        QFileDialog dialog(this, tr("保存样点解译包"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setFileMode(QFileDialog::AnyFile);
        dialog.setNameFilter(tr("样点解译包 (*.zip)"));
        dialog.setDefaultSuffix("zip");
        const QString default_path = pending ? RunPackagePath(pending_state)
            : review.value("last_export_path").toString();
        if (!default_path.isEmpty()) {
            const QFileInfo file(default_path);
            dialog.setDirectory(file.absolutePath());
            dialog.selectFile(file.fileName());
        } else {
            dialog.selectFile(QStringLiteral("sample_package.zip"));
        }
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        const QString target = dialog.selectedFiles().constFirst();
        if (!target.endsWith(".zip", Qt::CaseInsensitive)) {
            SetStatus(tr("样点解译包文件名须以 .zip 结尾。"), UiTheme::FeedbackState::kError);
            return;
        }
        if (pending) {
            const QJsonObject run = FindRunById(state_,
                pending_state.value("run_id").toString());
            if (run.isEmpty()) {
                SetStatus(tr("找不到待打包的样点记录，请重新生成样点。"),
                    UiTheme::FeedbackState::kError);
                return;
            }
            StartReviewJob(ReviewOperation::Export, target, parameters,
                pending_state.value("result").toObject(),
                run.value("request").toObject(),
                run.value("input_fingerprints").toObject(),
                true);
        } else {
            StartReviewJob(ReviewOperation::Export, target, parameters);
        }
    }

    static bool IsPackagePath(const QString& path) {
        const QFileInfo file(path);
        return file.isAbsolute() && file.isFile() && file.isReadable() && !file.isSymLink()
            && file.suffix().compare("zip", Qt::CaseInsensitive) == 0;
    }

    static bool IsReviewPackage(const QString& path) {
        if (!IsPackagePath(path)) return false;
        QFile archive(path);
        if (!archive.open(QIODevice::ReadOnly) || archive.read(4) != "PK\x03\x04") return false;
        // Inspect the archive in place using GDAL's ZIP filesystem, without extracting files.
        const QByteArray root = "/vsizip/{" + QFileInfo(path).absoluteFilePath().toUtf8() + "}/";
        for (const char* name : {"low.kml", "medium.kml", "high.kml", "interpretation.xlsx"}) {
            const QByteArray member = root + name;
            VSILFILE* file = VSIFOpenL(member.constData(), "rb");
            if (!file) return false;
            char data[256];
            const auto count = VSIFReadL(data, 1, sizeof(data), file);
            VSIFCloseL(file);
            const QByteArray header(data, static_cast<int>(count));
            if (qstrcmp(name, "interpretation.xlsx") == 0
                ? !header.startsWith("PK\x03\x04") : !header.contains("<kml")) return false;
        }
        return true;
    }

    void OpenPackage() {
        const QString path = state_.value("review").toObject()
            .value("last_export_path").toString();
        if (!IsReviewPackage(path)) {
            SetStatus(tr("找不到有效的样点解译包，请重新打包或另存为。"),
                UiTheme::FeedbackState::kWarning);
            RefreshButtons();
            return;
        }
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
            SetStatus(tr("无法打开解译包：%1").arg(QDir::toNativeSeparators(path)),
                UiTheme::FeedbackState::kError);
        }
    }

    void StartPackaging(bool automatic) {
        if (!state_.contains("pending") || IsBusy()
            || (process_ != nullptr && process_->IsRunning())) {
            return;
        }
        const QJsonObject pending = state_.value("pending").toObject();
        const QJsonObject run = FindRunById(state_, pending.value("run_id").toString());
        if (run.isEmpty() || !pending.value("result").isObject()) {
            SetStatus(tr("找不到待打包的样点记录，请重新生成样点。"),
                UiTheme::FeedbackState::kError);
            return;
        }
        const QString path = RunPackagePath(pending);
        if (path.isEmpty()) {
            FailPackaging(tr("原运行目录或解译包路径无效，请使用“另存为…”选择保存位置。"));
            return;
        }
        StartReviewJob(ReviewOperation::Export, path,
            pending.value("review_parameters").toObject(),
            pending.value("result").toObject(),
            run.value("request").toObject(),
            run.value("input_fingerprints").toObject(),
            true, automatic ? PackageMode::Automatic : PackageMode::Retry);
    }

    void RetryPackaging() {
        StartPackaging(false);
    }

    void CancelPackaging() {
        if (!active_review_ || !active_review_->publish_pending) {
            return;
        }
        auto job = std::move(active_review_);
        if (review_process_.state() != QProcess::NotRunning) {
            review_process_.kill();
            review_process_.waitForFinished(3000);
        }
        MarkPackagingCancelled(tr("解译包打包已取消，样点仍可重试打包。"));
    }

    void ImportReview() {
        if (!import_->isEnabled()) {
            return;
        }
        const QJsonObject review = state_.value("review").toObject();
        const QString path = QFileDialog::getOpenFileName(this, tr("导入解译结果（选择已填写的工作簿）"),
            review.value("last_import_path").toString(review.value("last_export_path").toString()),
            tr("Excel 工作簿 (*.xlsx)"));
        if (!path.isEmpty()) {
            StartReviewJob(ReviewOperation::Import, path, {});
        }
    }

    void StartReviewJob(ReviewOperation operation, const QString& path, const QJsonObject& parameters,
        const QJsonObject& sample_override = {}, const QJsonObject& sampling_override = {},
        const QJsonObject& fingerprint_override = {}, bool publish_pending = false,
        PackageMode package_mode = PackageMode::SaveAs) {
        // The native Save As dialog confirms replacement of an existing file.
        const bool overwrite_confirmed = operation == ReviewOperation::Export
            && package_mode == PackageMode::SaveAs && QFileInfo::exists(path);
        RefreshButtons();
        if (IsBusy() || (process_ != nullptr && process_->IsRunning())) return;
        if (!publish_pending) {
            if (operation == ReviewOperation::Export && !export_->isEnabled()) return;
            if (operation != ReviewOperation::Export && !import_->isEnabled()) return;
        }
        const QJsonObject published_run = PublishedRun(state_);
        QJsonObject result = sample_override;
        QJsonObject sampling = sampling_override;
        QJsonObject fingerprints = fingerprint_override;
        if (result.isEmpty()) {
            result = state_.value("published_result").toObject();
            sampling = published_run.value("request").toObject();
            fingerprints = published_run.value("input_fingerprints").toObject();
        }
        QHash<QString, QString> checked;
        const auto issues = CheckInputs(sampling, fingerprints, &checked, true);
        if (!publish_pending) {
            published_files_changed_ = !issues.messages.isEmpty();
            RefreshButtons();
        }
        if (!issues.messages.isEmpty()) {
            const QString error = issues.messages.first() + tr("。请恢复原文件或重新抽样。");
            if (publish_pending) {
                FailPackaging(error);
            } else {
                SetStatus(error, UiTheme::FeedbackState::kWarning);
            }
            return;
        }
        const QString worker = RuntimePath("SEED47_WORKER", "python/seed47/worker.py");
        if (!QFileInfo(worker).isFile()) {
            const QString error = tr("找不到评估程序：%1").arg(QDir::toNativeSeparators(worker));
            if (publish_pending) {
                FailPackaging(error);
            } else {
                SetStatus(error, UiTheme::FeedbackState::kError);
            }
            return;
        }
        auto job = std::make_unique<ReviewJob>();
        if (!job->directory.isValid()) {
            const QString error = tr("无法创建评估临时目录：%1").arg(job->directory.errorString());
            if (publish_pending) {
                FailPackaging(error);
            } else {
                SetStatus(error, UiTheme::FeedbackState::kError);
            }
            return;
        }
        job->operation = operation;
        job->path = path;
        job->overwrite_confirmed = overwrite_confirmed;
        job->parameters = parameters;
        job->sample_result = result;
        job->sampling_request = sampling;
        job->input_fingerprints = fingerprints;
        job->publish_pending = publish_pending;
        job->package_mode = package_mode;
        const bool importing = operation == ReviewOperation::Import;
        const bool reporting = operation == ReviewOperation::Accuracy;
        const QDir directory(job->directory.path());
        const QJsonObject review = state_.value("review").toObject();
        QJsonObject saved_plan = review.value("plan").toObject();
        if (saved_plan.value("sample_run_id").toString() != result.value("run_id").toString()) {
            saved_plan = QJsonObject();
        }
        QJsonObject request{
            {"protocol_version", 1}, {"operation", reporting ? "generate_accuracy" : importing ? "import_review" : "export_review"},
            {"job_id", result.value("job_id")}, {"run_id", job->run_id},
            {"output_dir", directory.filePath("output")}, {"sample_result", result},
            {"saved_plan", saved_plan}, {"legend", sampling.value("legend")},
        };
        if (reporting) {
            job->report_inputs_id = ReportInputsId();
            request.insert("published_run", published_run);
            request.insert("interpretation", review.value("interpretation"));
            request.insert("workbook_path", review.value("last_import_path").toString());
        } else if (importing) {
            request.insert("workbook_path", QFileInfo(path).absoluteFilePath());
        } else {
            request.insert("review_parameters", parameters);
            request.insert("year", sampling.value("year"));
        }
        QSaveFile request_file(directory.filePath("request.json"));
        const QByteArray bytes = QJsonDocument(request).toJson(QJsonDocument::Compact);
        if (!request_file.open(QIODevice::WriteOnly) || request_file.write(bytes) != bytes.size()
            || !request_file.commit()) {
            const QString error = tr("无法保存评估请求：%1").arg(request_file.errorString());
            if (publish_pending) {
                FailPackaging(error);
            } else {
                SetStatus(error, UiTheme::FeedbackState::kError);
            }
            return;
        }

        active_review_ = std::move(job);
        RefreshButtons();
        if (publish_pending) {
            progress_->setValue(qMax(progress_->value(), 92));
        }
        SetStatus(reporting ? tr("正在计算面积加权精度…")
            : importing ? tr("正在校验解译工作簿…")
            : package_mode == PackageMode::Automatic ? tr("样点已生成，正在自动生成解译包…")
            : tr("正在生成样点解译包…"));
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("PYTHONIOENCODING", "utf-8");
        review_process_.setProcessEnvironment(environment);
        review_process_.setWorkingDirectory(directory.path());
        review_process_.start(RuntimePath("SEED47_PYTHON", "out/seed47-python310/python.exe"),
            {"-B", "-u", worker, "--request", request_file.fileName()});
    }

    void StopReviewJob() {
        // Keep the temporary directory alive until the worker releases its files.
        auto stopped = std::move(active_review_);
        if (review_process_.state() != QProcess::NotRunning) {
            review_process_.kill();
            review_process_.waitForFinished(3000);
        }
    }

    void FinishReviewJob(bool completed, const QString& diagnostic) {
        if (!active_review_) return;
        // Keep task switching locked through validation, publication and the
        // modal preview, including nested event loops in the file pickers.
        finishing_review_ = true;
        PublishReviewJob(std::move(active_review_), completed, diagnostic);
        finishing_review_ = false;
        RefreshButtons();
    }

    void MarkPackagingCancelled(const QString& message) {
        FinishRunById(state_.value("pending").toObject().value("run_id").toString(), "cancelled", message);
        SetStatus(message);
        RefreshButtons();
    }

    void FailPackaging(const QString& message) {
        if (state_.contains("pending")) {
            const QString run_id = state_.value("pending").toObject()
                .value("run_id").toString();
            FinishRunById(run_id, "failed", message);
        }
        const QString detail = message.section('\n', 0, 0);
        SetStatus(tr("解译包打包失败：%1").arg(detail), UiTheme::FeedbackState::kError);
        if (!message.isEmpty()) {
            status_->setToolTip("<qt>" + message.toHtmlEscaped().replace('\n', "<br>") + "</qt>");
        }
        RefreshButtons();
    }

    void PublishReviewJob(std::unique_ptr<ReviewJob> job, bool completed, const QString& diagnostic) {
        const bool importing = job->operation == ReviewOperation::Import;
        const bool reporting = job->operation == ReviewOperation::Accuracy;
        if (!completed) {
            const QString message = reporting ? tr("土地覆盖精度报告生成失败，请检查解译结果。")
                : importing ? tr("导入解译结果失败，请检查工作簿是否可读取。")
                            : tr("样点解译包导出失败，请检查核验设置和保存位置。");
            SetStatus(diagnostic.isEmpty() ? message : message + tr("将鼠标停在此处查看详情。"),
                UiTheme::FeedbackState::kError);
            if (!diagnostic.isEmpty()) {
                status_->setToolTip("<qt>" + diagnostic.toHtmlEscaped().replace('\n', "<br>") + "</qt>");
            }
            if (job->publish_pending) {
                FailPackaging(message + (diagnostic.isEmpty() ? QString() : "\n" + diagnostic));
            }
            return;
        }

        const QDir output(QDir(job->directory.path()).filePath("output"));
        QFile result_file(output.filePath("result.json"));
        QJsonObject response;
        if (result_file.open(QIODevice::ReadOnly)) {
            response = QJsonDocument::fromJson(result_file.readAll()).object();
        }
        const QJsonObject published = job->sample_result;
        if (response.value("protocol_version").toInt() != 1 || response.value("run_id").toString() != job->run_id
            || response.value("job_id") != published.value("job_id")) {
            if (job->publish_pending) {
                FailPackaging(tr("评估结果与当前任务不一致。"));
            } else {
                SetStatus(tr("评估结果与当前任务不一致。"), UiTheme::FeedbackState::kError);
            }
            return;
        }
        if (reporting) {
            FinishAccuracy(*job, response, published, output);
        } else if (importing) {
            FinishImport(*job, response);
        } else {
            FinishExport(*job, response, output);
        }
    }

    void FinishExport(const ReviewJob& job, const QJsonObject& response, const QDir& output) {
        const QJsonObject plan = response.value("review_plan").toObject();
        QJsonObject review = state_.value("review").toObject();
        const QJsonObject previous = review.value("plan").toObject();
        const QJsonObject published = job.sample_result;
        const bool same_sample = previous.value("sample_run_id").toString()
            == published.value("run_id").toString();
        if (response.value("package").toString() != "sample_package.zip"
            || plan.value("parameters").toObject() != job.parameters || !ValidReviewPlan(plan, published)
            || (same_sample && previous.value("parameters").toObject() == job.parameters
                && previous != plan)) {
            const QString error = tr("样点解译包与当前任务或核验名单不一致。");
            if (job.publish_pending) {
                FailPackaging(error);
            } else {
                SetStatus(error, UiTheme::FeedbackState::kError);
            }
            return;
        }
        bool allow_overwrite = job.overwrite_confirmed;
        if (job.publish_pending) {
            if (job.package_mode != PackageMode::SaveAs) {
                allow_overwrite = QFileInfo::exists(job.path);
                if (allow_overwrite
                    && QMessageBox::warning(this, tr("确认覆盖解译包"),
                        tr("以下文件已存在，是否覆盖？\n%1").arg(QDir::toNativeSeparators(job.path)),
                        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
                    MarkPackagingCancelled(tr("已取消覆盖，待打包样点已保留，可使用“另存为…”。"));
                    return;
                }
            }
            // The worker can run for a while, and the overwrite prompt runs a nested event loop.
            QHash<QString, QString> checked;
            const auto issues = CheckInputs(job.sampling_request, job.input_fingerprints, &checked, true);
            if (!issues.messages.isEmpty()) {
                FailPackaging(issues.messages.first() + tr("。请恢复原文件或重新抽样。"));
                return;
            }
            if (job.package_mode != PackageMode::SaveAs
                && RunPackagePath(state_.value("pending").toObject()) != job.path) {
                FailPackaging(tr("运行目录或解译包路径已变化，请使用“另存为…”。"));
                return;
            }
        }
        QString error;
        if (!SaveGeneratedFile(output.filePath("sample_package.zip"), job.path, "PK\x03\x04",
                &error, allow_overwrite)) {
            if (job.publish_pending) {
                FailPackaging(error);
            } else {
                SetStatus(error, UiTheme::FeedbackState::kError);
            }
            return;
        }
        if (job.publish_pending) {
            // Keep the original form usable on failure, including when retrying an older package.
            const QSignalBlocker block_seed(seed_), block_model(model_dir_), block_spectral(spectral_);
            seed_->setText(QString::number(static_cast<qint64>(job.sampling_request.value("seed").toDouble())));
            model_dir_->setText(job.sampling_request.value("model_dir").toString());
            spectral_->setText(job.sampling_request.value("spectral_tiff").toString());
            mode_->setCurrentIndex(mode_->findData(job.parameters.value("review_mode").toString()));
            for (auto* ratio : {low_ratio_, medium_ratio_}) ratio->setToolTip({});
            original_ratios_.clear();
            state_.insert("published_result", published);
            state_.insert("review", QJsonObject{{"status", "exported"}, {"plan", plan},
                {"last_export_path", job.path}, {"exported_at", NowUtc()}});
            state_.insert("report", QJsonObject{{"status", "not_started"}});
            state_.remove("pending");
            published_files_changed_ = false;
            reference_warnings_.clear();
            selected_point_index_ = -1;
            FinishRunById(published.value("run_id").toString(), "succeeded",
                tr("评估样点与解译包已生成。"));
            progress_->setValue(100);
            RefreshReviewSummary();
            RefreshButtons();
            const bool preview = DisplayPublishedPoints();
            if (preview) {
                SetStatus(tr("评估样点已生成，解译包已保存：%1")
                    .arg(QDir::toNativeSeparators(job.path)), UiTheme::FeedbackState::kSuccess);
            } else {
                SetStatus(tr("评估样点已生成，解译包已保存，但分类图预览不可用：%1")
                    .arg(QDir::toNativeSeparators(job.path)), UiTheme::FeedbackState::kWarning);
            }
            return;
        }
        if (previous != plan) {
            review = QJsonObject{{"status", "exported"}, {"plan", plan}};
            state_.insert("report", QJsonObject{{"status", "not_started"}});
        }
        review.insert("last_export_path", job.path);
        review.insert("exported_at", NowUtc());
        state_.insert("review", review);
        UpdateSelectedPoint(selected_point_index_);
        RefreshReviewSummary();
        RefreshButtons();
        NotifyChanged();
        SetStatus(tr("样点解译包已导出：%1").arg(QDir::toNativeSeparators(job.path)), UiTheme::FeedbackState::kSuccess);
    }

    void ShowImportIssues(const QJsonArray& issues) {
        QStringList details;
        for (const QJsonValue& value : issues) {
            const QJsonObject issue = value.toObject();
            const QString sheet = issue.value("sheet").toString();
            const int row = issue.value("row").toInt();
            const QString point = issue.value("point_id").toString();
            const QString message = issue.value("message").toString();
            details.append(point.isEmpty() ? tr("「%1」第 %2 行：%3").arg(sheet).arg(row).arg(message)
                : tr("「%1」第 %2 行，点 %3：%4").arg(sheet).arg(row).arg(point, message));
        }
        const QString heading = tr("解译结果有 %1 处错误，修正后可重新导入。").arg(details.size());
        SetStatus(heading + "\n" + details.join('\n'), UiTheme::FeedbackState::kError);
        QMessageBox dialog(QMessageBox::Warning, tr("解译结果未通过校验"), heading + "\n\n" + details.first(),
            QMessageBox::Ok, this);
        dialog.button(QMessageBox::Ok)->setText(tr("确定"));
        dialog.setTextFormat(Qt::PlainText);
        dialog.setDetailedText(details.join('\n'));
        dialog.exec();
    }

    void FinishImport(const ReviewJob& job, const QJsonObject& response) {
        const QJsonValue validation = response.value("issues");
        const QJsonArray issues = validation.toArray();
        if (!issues.isEmpty()) {
            ShowImportIssues(issues);
            return;
        }
        QJsonObject review = state_.value("review").toObject();
        const QJsonObject interpretation = response.value("interpretation").toObject();
        const QJsonArray codes = PublishedRun(state_).value("request").toObject().value("legend_codes").toArray();
        if (!validation.isArray() || !ValidInterpretation(interpretation, review.value("plan").toObject(), codes)) {
            SetStatus(tr("解译结果与已发布样点或核验计划不一致。"), UiTheme::FeedbackState::kError);
            return;
        }
        // The workbook path is printed in both report formats, outside the numerical hash.
        if (review.value("interpretation").toObject() != interpretation
            || review.value("last_import_path").toString() != job.path) {
            state_.insert("report", QJsonObject{{"status", "not_started"}});
        }
        review.insert("status", "interpreted");
        review.insert("interpretation", interpretation);
        review.insert("last_import_path", job.path);
        review.insert("imported_at", NowUtc());
        state_.insert("review", review);
        UpdateSelectedPoint(selected_point_index_);
        RefreshReviewSummary();
        RefreshButtons();
        NotifyChanged();
        SetStatus(tr("解译结果校验通过。请保存任务以保留本次解译结果。"), UiTheme::FeedbackState::kSuccess);
    }


    void FinishAccuracy(const ReviewJob& job, const QJsonObject& response, const QJsonObject& published,
        const QDir& output) {
        QFile html(output.filePath("accuracy.html"));
        const QString excel = output.filePath("accuracy.xlsx");
        if (job.report_inputs_id != ReportInputsId() || response.value("sample_run_id") != published.value("run_id")
            || response.value("accuracy").toObject().isEmpty() || !html.open(QIODevice::ReadOnly)
            || !html.peek(15).startsWith("<!DOCTYPE html>") || !QFileInfo(excel).isFile()) {
            SetStatus(tr("土地覆盖精度报告不完整，或与当前样点、核验计划和解译结果不一致。"), UiTheme::FeedbackState::kError);
            return;
        }
        state_.insert("report", QJsonObject{{"status", "generated"}, {"inputs_id", job.report_inputs_id},
            {"generated_at", NowUtc()}});
        RefreshReviewSummary();
        NotifyChanged();
        SetStatus(tr("已生成土地覆盖精度报告。"), UiTheme::FeedbackState::kSuccess);

        QDialog dialog(this);
        dialog.setObjectName("seed47_accuracy_dialog");
        dialog.setWindowTitle(tr("土地覆盖精度报告"));
        dialog.resize(QSize(900, 670).boundedTo(window()->size()));
        auto* layout = new QVBoxLayout(&dialog);
        auto* preview = new QTextBrowser(&dialog);
        preview->setObjectName("seed47_accuracy_preview");
        preview->setHtml(QString::fromUtf8(html.readAll()));
        html.close();
        layout->addWidget(preview);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
        buttons->button(QDialogButtonBox::Close)->setText(tr("关闭"));
        auto* save_html = buttons->addButton(tr("导出 HTML…"), QDialogButtonBox::ActionRole);
        save_html->setObjectName("seed47_save_accuracy_html");
        auto* save_excel = buttons->addButton(tr("导出 Excel…"), QDialogButtonBox::ActionRole);
        save_excel->setObjectName("seed47_save_accuracy_excel");
        connect(save_html, &QPushButton::clicked, &dialog, [&] {
            SaveAccuracyFile(&dialog, html.fileName(), "html", tr("HTML 报告 (*.html)"), "<!DOCTYPE html>");
        });
        connect(save_excel, &QPushButton::clicked, &dialog, [&] {
            SaveAccuracyFile(&dialog, excel, "xlsx", tr("Excel 报告 (*.xlsx)"), "PK\x03\x04");
        });
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        dialog.exec();
    }

    void SaveAccuracyFile(QWidget* parent, const QString& source, const QString& suffix,
        const QString& filter, const QByteArray& signature) {
        QFileDialog dialog(parent, tr("保存土地覆盖精度报告"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setFileMode(QFileDialog::AnyFile);
        dialog.setNameFilter(filter);
        dialog.setDefaultSuffix(suffix);
        dialog.selectFile("accuracy." + suffix);
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        const QString target = dialog.selectedFiles().constFirst();
        QString error;
        if (!target.endsWith("." + suffix, Qt::CaseInsensitive)) {
            error = tr("精度报告文件名须以 .%1 结尾。").arg(suffix);
        } else if (SaveGeneratedFile(source, target, signature, &error)) {
            return;
        }
        QMessageBox::warning(parent, tr("导出土地覆盖精度报告失败"), error);
    }

    void Start() {
        QJsonObject request;
        if (!ReadRequest(&request)) {
            return;
        }
        if (process_->IsRunning()) {
            SetStatus(tr("已有评估请求正在运行。"), UiTheme::FeedbackState::kWarning);
            RefreshButtons();
            return;
        }
        if (IsBusy() || !ConfirmReplacement(true)) return;
        const QString product_path = request.value("product_tiff").toString();
        const QString app_data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        const sampling::Seed47RunRequest options{
            RuntimePath("SEED47_PYTHON", "out/seed47-python310/python.exe"),
            RuntimePath("SEED47_WORKER", "python/seed47/worker.py"),
            QFileInfo(product_path).absolutePath(),
            app_data.isEmpty() ? QString() : QDir(app_data).filePath("seed47/runs"),
            request,
        };
        Capture(false);
        QJsonObject fingerprints;
        if (!RunInputCheck(tr("正在核对分类图与预览…"), [&]() -> QString {
                fingerprints = FingerprintInputs(request, {}, &scan_cancelled_);
                return {};
            })) return;
        if (!MatchesPreview(fingerprints)) {
            ClearProductPreview();
            LoadProductPreview(false);
            SetStatus(tr("分类图或附属文件已改变，本次抽样未启动。请检查分类图和图例后重试。"),
                UiTheme::FeedbackState::kWarning);
            return;
        }
        // The published result keeps its own run snapshot when the editable form changes.
        state_.insert("form_fingerprints", fingerprints);
        QJsonArray runs = state_.value("runs").toArray();
        runs.append(QJsonObject{{"request", request}, {"input_fingerprints", fingerprints},
            {"attempt_id", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"status", "running"}, {"started_at", NowUtc()}});
        state_.insert("runs", runs);
        owns_run_ = true;
        NotifyChanged();
        progress_->setValue(0);
        SetStatus(tr("正在启动抽样…"));
        const QString error = process_->Start(options);
        if (!error.isEmpty()) {
            owns_run_ = false;
            FinishRun("failed", error);
            SetStatus(error, UiTheme::FeedbackState::kError);
        }
        RefreshButtons();
    }

    void UpdateSelectedPoint(int index) {
        selected_point_index_ = index;
        if (selected_point_label_ == nullptr) {
            return;
        }
        if (index < 0) {
            selected_point_label_->hide();
            return;
        }
        const QJsonObject result = state_.value("published_result").toObject();
        const QJsonArray points = result.value("points").toArray();
        if (index >= points.size()) {
            selected_point_label_->hide();
            return;
        }
        const QJsonObject point = points.at(index).toObject();
        const QString point_id = point.value("point_id").toString();
        const qint64 product_code = static_cast<qint64>(point.value("product_code").toDouble());
        QString product_name;
        const QJsonObject request = PublishedRun(state_).value("request").toObject();
        for (const QJsonValue& value : request.value("legend").toArray()) {
            const QJsonObject entry = value.toObject();
            if (static_cast<qint64>(entry.value("code").toDouble()) == product_code) {
                product_name = entry.value("name").toString();
                break;
            }
        }
        if (product_name.isEmpty()) {
            for (const LegendRow& row : legend_rows_) {
                if (row.code == product_code) {
                    product_name = row.name_edit == nullptr
                        ? row.name : row.name_edit->text().trimmed();
                    break;
                }
            }
        }
        if (product_name.isEmpty()) {
            product_name = tr("未命名类别");
        }
        const QJsonObject review = state_.value("review").toObject();
        bool required = false;
        for (const QJsonValue& value : review.value("plan").toObject()
                 .value("points").toArray()) {
            const QJsonObject plan_point = value.toObject();
            if (plan_point.value("point_id").toString() == point_id) {
                required = plan_point.value("required").toBool();
                break;
            }
        }
        bool interpreted = false;
        for (const QJsonValue& value : review.value("interpretation").toObject()
                 .value("records").toArray()) {
            const QJsonObject record = value.toObject();
            if (record.value("point_id").toString() == point_id) {
                interpreted = !record.value("reference_code").isNull()
                    && !record.value("reference_code").isUndefined();
                break;
            }
        }
        const QString state_text = interpreted ? tr("已核验")
            : required ? tr("待核验（必填）") : tr("待核验（选填）");
        selected_point_label_->setText(
            tr("选中样点：%1 · 产品编码 %2 · %3 · %4")
                .arg(point_id).arg(product_code).arg(product_name).arg(state_text));
        selected_point_label_->show();
    }

    bool DisplayPublishedPoints() {
        const QJsonObject result = state_.value("published_result").toObject();
        const QJsonObject run = PublishedRun(state_);
        QVector<sampling::Sample> samples;
        if (!classification_reader_ || result.isEmpty()
            || run.value("request").toObject().value("product_tiff").toString() != loaded_product_
            || !MatchesPreview(run.value("input_fingerprints").toObject())
            || !MatchesEvaluationGrid(classification_reader_->info(), result.value("grid").toObject())
            || !ResultSamples(result, &samples)) {
            map_->ClearLayer(MapLayerType::kSamplePoints);
            UpdateSelectedPoint(-1);
            points_visible_->setEnabled(false);
            return false;
        }
        map_->SetCompactSampleStyle(true);
        map_->SetSamplePoints(samples);
        map_->SetActiveLayer(MapLayerType::kSamplePoints);
        map_->SetLayerVisible(MapLayerType::kSamplePoints, points_visible_->isChecked());
        map_->FitToVisibleLayers();
        map_->SelectSample(-1);
        UpdateSelectedPoint(-1);

        RefreshButtons();
        summary_->show();
        return true;
    }

    QPointer<MapCanvas> map_;
    const std::function<void()> changed_;
    QString job_id_;
    QJsonObject initial_form_;
    QJsonObject state_;
    QStringList reference_warnings_;
    bool restoring_ = false;
    bool comparing_ = false;
    bool published_files_changed_ = false;
    bool was_busy_ = false;
    bool finishing_review_ = false;
    sampling::Seed47Process* process_ = nullptr;
    bool owns_run_ = false;
    QLineEdit* product_ = nullptr;
    QLineEdit* spectral_ = nullptr;
    QLineEdit* model_dir_ = nullptr;
    QLineEdit* year_ = nullptr;
    QLineEdit* gee_project_ = nullptr;
    QWidget* legend_container_ = nullptr;
    QGridLayout* legend_grid_ = nullptr;
    QLabel* palette_status_ = nullptr;
    QPushButton* import_palette_ = nullptr;
    QVector<LegendRow> legend_rows_;
    QString palette_source_;
    bool scanning_ = false;
    std::atomic_bool scan_cancelled_{false};
    QString legend_product_;
    QJsonObject preview_fingerprints_;
    QString loaded_product_;
    QString product_fingerprint_;
    std::unique_ptr<sampling::RasterReader> classification_reader_;
    QMap<int, qint64> class_counts_;
    qint64 loaded_valid_pixel_count_ = 0;
    QTimer* product_load_timer_ = nullptr;
    QLineEdit* seed_ = nullptr;
    QLineEdit* budget_ = nullptr;
    QLineEdit* low_ = nullptr;
    QLineEdit* review_ = nullptr;
    QComboBox* mode_ = nullptr;
    QDoubleSpinBox* low_ratio_ = nullptr;
    QDoubleSpinBox* medium_ratio_ = nullptr;
    QHash<const QDoubleSpinBox*, QString> original_ratios_;
    QPushButton* start_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* open_package_ = nullptr;
    QPushButton* retry_packaging_ = nullptr;
    QPushButton* export_ = nullptr;
    QPushButton* import_ = nullptr;
    QPushButton* report_ = nullptr;
    QLabel* report_status_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* selected_point_label_ = nullptr;
    QLabel* review_summary_ = nullptr;
    QLabel* package_label_ = nullptr;
    QCheckBox* points_visible_ = nullptr;
    int selected_point_index_ = -1;
    QProcess review_process_;
    std::unique_ptr<ReviewJob> active_review_;
};

}  // namespace

namespace remote_sampling_validator_internal {

QString Seed47ProgressText(const QJsonObject& event) {
    const auto status = event.value("status").toString();
    if (status == "succeeded") return QObject::tr("正在校验评估结果…");
    if (status == "failed") return QObject::tr("评估失败，正在读取错误信息…");

    const auto stage = event.value("stage").toString();
    if (stage == "prepare") return QObject::tr("正在准备评估…");
    if (stage == "check_models") return QObject::tr("正在检查评估模型…");
    if (stage == "sample_local" || stage == "sample_gee") {
        return QObject::tr("正在计算误分类风险并生成评估样点…");
    }
    if (stage == "gee_initialize") return QObject::tr("正在连接 GEE 并检查授权…");
    if (stage == "gee_auth") return QObject::tr("请在 5 分钟内完成 GEE 授权。若浏览器未打开，请检查默认浏览器后取消并重试。");
    if (stage == "gee_composite") return QObject::tr("正在合成季度与年度光谱…");
    if (stage == "gee_download") return QObject::tr("正在下载 GEE 光谱分块…");
    if (stage == "gee_observations") return QObject::tr("正在检查有效光谱观测…");
    if (stage == "b_risk") return QObject::tr("正在计算误分类风险…");
    if (stage == "ppo_sampling") return QObject::tr("正在生成评估样点…");
    if (stage == "export_review") return QObject::tr("正在生成解译包…");
    if (stage == "write_result") return QObject::tr("正在保存评估结果…");
    return QObject::tr("正在处理评估请求…");
}

QString ValidateSeed47Project(const QJsonValue& value) {
    const QJsonObject state = value.toObject();
    if (state.value("version").toInt() != kSeed47ProjectVersion) {
        return QObject::tr("土地覆盖精度评估工程数据版本无效或不受支持。");
    }
    const QJsonObject form = state.value("form").toObject();
    for (const auto* key : {"product_tiff", "spectral_tiff", "model_dir", "year", "gee_project",
            "seed", "budget", "t_low", "t_review", "low_ratio", "medium_ratio", "legend", "review_mode"}) {
        if (!form.value(key).isString()) {
            return QObject::tr("土地覆盖精度评估工程表单字段无效：%1").arg(QString::fromLatin1(key));
        }
    }
    const QString job_id = state.value("job_id").toString();
    const QString mode = form.value("review_mode").toString();
    if (QUuid(job_id).isNull() || (mode != "full" && mode != "random")
        || !state.value("runs").isArray() || !state.value("form_fingerprints").isObject()
        || state.value("review").toObject().value("status").toString().isEmpty()
        || state.value("report").toObject().value("status").toString().isEmpty()) {
        return QObject::tr("土地覆盖精度评估工程的任务标识、表单、运行记录或核验与报告状态无效。");
    }

    for (const auto* key : {"product_tiff", "spectral_tiff", "model_dir"}) {
        const QString path = form.value(key).toString();
        if (!path.isEmpty() && !QDir::isAbsolutePath(path)) {
            return QObject::tr("土地覆盖精度评估工程表单的输入路径无效：%1").arg(path);
        }
    }
    const QJsonObject draft_fingerprints = state.value("form_fingerprints").toObject();
    for (const InputFile& file : InputFiles(form)) {
        const QJsonValue fingerprint = draft_fingerprints.value(file.path);
        if (!fingerprint.isUndefined() && (!fingerprint.isString()
            || (!fingerprint.toString().isEmpty() && !IsSha256(fingerprint)))) {
            return QObject::tr("土地覆盖精度评估工程表单的输入指纹无效：%1").arg(file.path);
        }
    }

    const QJsonArray runs = state.value("runs").toArray();
    QSet<QString> attempt_ids;
    QSet<QString> run_ids;
    QString last_success;
    for (int index = 0; index < runs.size(); ++index) {
        const QJsonObject run = runs.at(index).toObject();
        const QString attempt_id = run.value("attempt_id").toString();
        const QString run_id = run.value("run_id").toString();
        const QString status = run.value("status").toString();
        const QJsonObject request = run.value("request").toObject();
        const QString operation = request.value("operation").toString();
        const int budget = request.value("budget").toInt();
        const double seed = request.value("seed").toDouble(-1);
        const QJsonValue t_low = request.value("t_low");
        const QJsonValue t_review = request.value("t_review");
        const QString review_mode = request.value("review_mode").toString();
        const QJsonObject ratios = request.value("review_ratios").toObject();
        const bool finished = status == "succeeded" || status == "failed" || status == "cancelled";
        if (QUuid(attempt_id).isNull() || attempt_ids.contains(attempt_id)
            || (run.contains("run_id") && (QUuid(run_id).isNull() || run_ids.contains(run_id)))
            || (status == "succeeded" && run_id.isEmpty())
            || (!finished && status != "interrupted" && (status != "running" || index != runs.size() - 1))
            || !QDateTime::fromString(run.value("started_at").toString(), Qt::ISODateWithMs).isValid()
            || (finished && (!run.value("message").isString()
                || !QDateTime::fromString(run.value("finished_at").toString(), Qt::ISODateWithMs).isValid()))
            || request.value("job_id") != state.value("job_id")
            || request.value("protocol_version").toInt() != 1
            || (operation != "sample_local" && operation != "sample_gee")
            || seed < 0 || std::trunc(seed) != seed
            || budget < 1 || budget > kMaxSeed47Budget
            || request.value("year").toInt() < 1 || request.value("year").toInt() > 9998
            || (operation == "sample_gee" && (!request.value("gee_project").isString()
                || request.value("gee_project").toString().trimmed().isEmpty()))
            || request.value("legend_codes").toArray().isEmpty()
            || !IsRatio(t_low) || !IsRatio(t_review) || t_low.toDouble() >= t_review.toDouble()
            || (review_mode != "full" && review_mode != "random")
            || (review_mode == "random" && (!IsRatio(ratios.value("low")) || !IsRatio(ratios.value("medium"))))
            || !run.value("input_fingerprints").isObject()) {
            return QObject::tr("土地覆盖精度评估工程第 %1 条运行记录无效。").arg(index + 1);
        }
        const QJsonObject fingerprints = run.value("input_fingerprints").toObject();
        if (!QDir::isAbsolutePath(request.value("product_tiff").toString())
            || !QDir::isAbsolutePath(request.value("model_dir").toString())
            || (operation == "sample_local"
                && !QDir::isAbsolutePath(request.value("spectral_tiff").toString()))) {
            return QObject::tr("土地覆盖精度评估工程第 %1 条运行记录的输入路径无效。").arg(index + 1);
        }
        for (const InputFile& file : InputFiles(request)) {
            const QJsonValue fingerprint = fingerprints.value(file.path);
            const bool can_be_empty = status != "succeeded" || file.optional;
            if (!IsSha256(fingerprint) && !(can_be_empty && fingerprint.isString()
                && fingerprint.toString().isEmpty())) {
                return QObject::tr("土地覆盖精度评估工程第 %1 条运行记录的输入指纹无效。").arg(index + 1);
            }
        }
        attempt_ids.insert(attempt_id);
        if (!run_id.isEmpty()) {
            run_ids.insert(run_id);
        }
        if (status == "succeeded") {
            last_success = run_id;
        }
    }

    const QJsonValue published = state.value("published_result");
    const QJsonObject review = state.value("review").toObject();
    const QString review_status = review.value("status").toString();
    const bool has_interpretation = review.contains("interpretation") || review_status == "interpreted";
    const bool has_review = has_interpretation || review.contains("plan") || review_status == "exported";
    const QJsonValue pending_value = state.value("pending");
    const bool has_pending = state.contains("pending");
    if (last_success.isEmpty() && published.isUndefined() && !has_review && !has_pending) {
        return {};
    }
    if (has_pending) {
        const QJsonObject pending = pending_value.toObject();
        const QJsonObject pending_result = pending.value("result").toObject();
        const QString pending_run_id = pending.value("run_id").toString();
        QJsonObject pending_run;
        for (const QJsonValue& value : runs) {
            if (value.toObject().value("run_id").toString() == pending_run_id) {
                pending_run = value.toObject();
                break;
            }
        }
        if (!pending_value.isObject() || pending_run.isEmpty()
            || pending.value("review_parameters").toObject().isEmpty()
            || !QDir::isAbsolutePath(pending.value("target").toString())
            || pending_result.value("run_id").toString() != pending_run_id) {
            return QObject::tr("土地覆盖精度评估工程的待打包样点数据无效。");
        }
        QJsonObject published_run = pending_run;
        published_run.insert("status", "succeeded");
        if (!ValidPublishedResult(pending_result, published_run)) {
            return QObject::tr("土地覆盖精度评估工程的待打包成果无效。");
        }
    }
    if (has_pending && !has_review && published.isUndefined()) {
        return {};
    }
    const QJsonObject result = published.toObject();
    if (last_success.isEmpty() || result.value("run_id").toString() != last_success
        || !ValidPublishedResult(result, PublishedRun(state))) {
        return QObject::tr("土地覆盖精度评估工程已发布成果的模型、网格、样点、原抽样层或运行标识无效。");
    }
    const QJsonObject plan = review.value("plan").toObject();
    if (has_review && !ValidReviewPlan(plan, result)) {
        return QObject::tr("土地覆盖精度评估工程的核验名单与已发布样点不一致。");
    }
    const QJsonArray codes = PublishedRun(state).value("request").toObject().value("legend_codes").toArray();
    if (has_interpretation && (review_status != "interpreted"
        || !ValidInterpretation(review.value("interpretation").toObject(), plan, codes))) {
        return QObject::tr("土地覆盖精度评估工程的解译结果与已保存的核验计划或图例不一致。");
    }
    return {};
}

}  // namespace remote_sampling_validator_internal

int RemoteSamplingValidator::CreateSeed47Page(MapCanvas* map) {
    auto* page = new Seed47Page(map, task_tab_widget_, [this] {
        task_state_.seed47 = static_cast<Seed47Page*>(seed47_page_)->Capture(false);
        MarkDirty();
    });
    seed47_page_ = page;
    page->busy_changed = [this, page] {
        UpdateBatchButtons();
        save_task_action_->setEnabled(!page->IsScanning());
    };
    // The window creates the shared QProcess controller after its central area.
    QTimer::singleShot(0, page, [this, page] { page->Bind(findChild<sampling::Seed47Process*>()); });
    return task_tab_widget_->addTab(page, tr("土地覆盖精度评估"));
}

bool RemoteSamplingValidator::Seed47Busy(bool review_only) const {
    const auto* page = static_cast<const Seed47Page*>(seed47_page_);
    return page && (review_only ? page->IsReviewBusy() : page->IsBusy());
}

void RemoteSamplingValidator::CaptureSeed47State() {
    if (seed47_page_ != nullptr) {
        task_state_.seed47 = static_cast<Seed47Page*>(seed47_page_)->Capture(true);
        if (!task_state_.seed47.isEmpty()) {
            task_state_.current_page_index = task_tab_widget_->currentIndex();
        }
    }
}

QStringList RemoteSamplingValidator::RestoreSeed47State() {
    if (seed47_page_ == nullptr) {
        return {};
    }
    auto* page = static_cast<Seed47Page*>(seed47_page_);
    const QStringList warnings = page->Restore(task_state_.seed47);
    task_state_.seed47 = page->Capture(false);
    return warnings;
}
