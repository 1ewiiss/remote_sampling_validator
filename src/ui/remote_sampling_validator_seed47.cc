#include "src/ui/remote_sampling_validator.h"

#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <utility>

#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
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
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSet>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTimer>
#include <QTransform>
#include <QUuid>
#include <QVBoxLayout>

#include "src/core/raster_reader.h"
#include "src/core/seed47_process.h"
#include "src/ui/map_canvas.h"
#include "src/ui/ui_theme.h"

namespace {

constexpr int kMaxSeed47Budget = 800;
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

QString FileSha256(const QString& path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) || !hash.addData(&file)) {
        return {};
    }
    return QString::fromLatin1(hash.result().toHex());
}

QJsonObject FingerprintInputs(const QJsonObject& inputs, const QJsonObject& saved = {}) {
    QJsonObject fingerprints;
    for (const InputFile& file : InputFiles(inputs)) {
        const QJsonValue previous = saved.value(file.path);
        fingerprints.insert(file.path, previous.isString() ? previous.toString() : FileSha256(file.path));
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

bool SaveGeneratedFile(const QString& source, const QString& target, const QByteArray& signature, QString* error) {
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly) || !input.peek(signature.size()).startsWith(signature)) {
        *error = QObject::tr("无法读取待导出的文件：%1").arg(QDir::toNativeSeparators(source));
        return false;
    }

    QSaveFile output(target);
    if (output.open(QIODevice::WriteOnly)) {
        char buffer[64 * 1024];
        qint64 read = input.read(buffer, sizeof(buffer));
        while (read > 0 && output.write(buffer, read) == read) {
            read = input.read(buffer, sizeof(buffer));
        }
        if (read == 0 && output.commit()) {
            return true;
        }
    }
    *error = QObject::tr("无法保存文件：%1\n%2").arg(QDir::toNativeSeparators(target),
        input.error() == QFileDevice::NoError ? output.errorString() : input.errorString());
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

        auto* inputs = new QGroupBox(tr("评估输入"), body);
        auto* input_form = new QFormLayout(inputs);
        input_form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        input_form->setVerticalSpacing(4);
        product_ = AddPath(input_form, tr("土地覆盖分类图"), "seed47_product", false);
        product_->setToolTip(tr("选择带坐标系的单波段 GeoTIFF，图例需覆盖所有有效地类编码。"));
        spectral_ = AddPath(input_form, tr("24 波段光谱影像"), "seed47_spectral", false);
        spectral_->setToolTip(tr("选择与土地覆盖分类图对齐的本地 GeoTIFF，按 S1–S4 季度排列波段。"));
        model_dir_ = AddPath(input_form, tr("评估模型目录"), "seed47_model_dir", true);
        model_dir_->setToolTip(tr("选择包含 manifest.json 和 Seed 47 模型权重的目录。"));
        model_dir_->setText(qEnvironmentVariable("SEED47_MODEL_DIR"));
        year_ = AddField(input_form, tr("产品年份"), "seed47_year");
        year_->setPlaceholderText(tr("四位年份"));
        gee_project_ = AddField(input_form, tr("Google Earth Engine 项目 ID"), "seed47_gee_project");
        gee_project_->setPlaceholderText(tr("本地评估可留空"));
        gee_project_->setToolTip(tr("本地评估使用所选光谱影像，可留空。联网获取光谱需通过 Python worker 的 sample_gee 操作提交项目 ID。"));
        legend_ = new QPlainTextEdit(inputs);
        legend_->setObjectName("seed47_legend");
        legend_->setPlaceholderText(tr("每行填写 编码=类别名称"));
        legend_->setFixedHeight(76);
        input_form->addRow(tr("产品图例"), legend_);
        body_layout->addWidget(inputs);

        auto* parameters = new QGroupBox(tr("抽样与核验"), body);
        auto* parameter_form = new QFormLayout(parameters);
        parameter_form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        parameter_form->setVerticalSpacing(4);
        seed_ = AddField(parameter_form, tr("抽样种子"), "seed47_seed");
        seed_->setPlaceholderText(tr("非负整数"));
        seed_->setToolTip(tr("输入、模型和其他参数相同时，使用相同的抽样种子可复现抽样结果。"));
        budget_ = AddField(parameter_form, tr("目标样点数"), "seed47_budget");
        budget_->setPlaceholderText(tr("1–%1").arg(kMaxSeed47Budget));
        budget_->setToolTip(tr("目标样点数须覆盖全部非空抽样层。实际下限由图中的有效地类和风险分层决定。"));
        low_ = AddField(parameter_form, tr("低风险上限"), "seed47_low");
        review_ = AddField(parameter_form, tr("中风险上限"), "seed47_review");
        low_->setToolTip(tr("误分类风险小于或等于此值的样点归为低风险。"));
        review_->setToolTip(tr("风险高于低风险上限且不超过此值的样点归为中风险，超过此值才归为高风险。"));
        low_->setPlaceholderText(tr("0–1"));
        review_->setPlaceholderText(tr("大于低风险上限"));
        mode_ = new QComboBox(parameters);
        mode_->setObjectName("seed47_review_mode");
        mode_->addItem(tr("全量核验"), "full");
        mode_->addItem(tr("分层随机核验"), "random");
        mode_->setToolTip(tr("全量核验需填写所有样点。分层随机核验时，高风险样点全部必填，低、中风险样点按原抽样层分组抽查。"));
        parameter_form->addRow(tr("核验方式"), mode_);
        auto* random_fields = new QWidget(parameters);
        auto* random_form = new QFormLayout(random_fields);
        random_form->setContentsMargins(0, 0, 0, 0);
        random_form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        random_form->setVerticalSpacing(4);
        low_ratio_ = AddField(random_form, tr("低风险核验比例"), "seed47_low_ratio");
        medium_ratio_ = AddField(random_form, tr("中风险核验比例"), "seed47_medium_ratio");
        low_ratio_->setPlaceholderText(tr("0–1"));
        medium_ratio_->setPlaceholderText(tr("0–1"));
        parameter_form->addRow(random_fields);
        random_fields->hide();
        connect(mode_, QOverload<int>::of(&QComboBox::currentIndexChanged), random_fields,
            [this, random_fields] { random_fields->setVisible(mode_->currentData().toString() == "random"); });
        body_layout->addWidget(parameters);
        body_layout->addStretch();
        scroll->setWidget(body);
        layout->addWidget(scroll, 1);

        auto* controls = new QGridLayout();
        start_ = new QPushButton(tr("生成评估样点"), this);
        start_->setObjectName("seed47_start");
        start_->setToolTip(tr("使用本地分类图和光谱影像生成样点，完成后在地图上查看。"));
        start_->setEnabled(false);
        UiTheme::SetControlRole(start_, UiTheme::ControlRole::kPrimary);
        cancel_ = new QPushButton(tr("取消抽样"), this);
        cancel_->setToolTip(tr("停止本次抽样，保留上次成功生成的样点。"));
        cancel_->setObjectName("seed47_cancel");
        cancel_->setEnabled(false);
        export_ = new QPushButton(tr("导出样点解译包…"), this);
        export_->setObjectName("seed47_export_review");
        export_->setEnabled(false);
        export_->setToolTip(tr("按当前核验设置将样点导出为 ZIP，内含 KML 文件和解译工作簿。"));
        import_ = new QPushButton(tr("导入解译结果…"), this);
        import_->setObjectName("seed47_import_review");
        import_->setEnabled(false);
        import_->setToolTip(tr("选择已填写的 .xlsx 工作簿，校验通过后将参考类别导入当前工程。"));
        controls->addWidget(start_, 0, 0);
        controls->addWidget(cancel_, 0, 1);
        controls->addWidget(export_, 1, 0);
        controls->addWidget(import_, 1, 1);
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
        review_summary_ = new QLabel(this);
        review_summary_->setObjectName("seed47_review_summary");
        review_summary_->setWordWrap(true);
        review_summary_->hide();
        UiTheme::SetTextRole(review_summary_, UiTheme::TextRole::kSecondary);
        layout->addWidget(review_summary_);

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
            SetStatus(tr("正在取消抽样…"));
            process_->Cancel();
        });
        initial_form_ = ReadForm();
        for (const auto& field : TextFields()) {
            connect(field.second, &QLineEdit::textChanged, this, [this] { NotifyChanged(); });
        }
        connect(legend_, &QPlainTextEdit::textChanged, this, [this] { NotifyChanged(); });
        connect(mode_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { NotifyChanged(); });
    }

    ~Seed47Page() override { StopReviewJob(); }

    bool IsReviewBusy() const { return active_review_ != nullptr || finishing_review_; }
    bool IsBusy() const { return owns_run_ || IsReviewBusy(); }
    std::function<void()> busy_changed;

    QJsonObject Capture(bool fingerprint) {
        const QJsonObject form = ReadForm();
        if (state_.isEmpty() && form == initial_form_) {
            return {};
        }
        state_.insert("version", kSeed47ProjectVersion);
        state_.insert("job_id", job_id_);
        state_.insert("form", form);
        const QJsonObject previous = state_.value("form_fingerprints").toObject();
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
        state_ = state;
        published_files_changed_ = false;
        job_id_ = state.value("job_id").toString();
        if (state.isEmpty()) {
            job_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        const QJsonObject form = state.isEmpty() ? initial_form_ : state.value("form").toObject();
        for (const auto& field : TextFields()) {
            field.second->setText(form.value(field.first).toString());
        }
        legend_->setPlainText(form.value("legend").toString());
        mode_->setCurrentIndex(mode_->findData(form.value("review_mode").toString()));
        map_->ClearAllLayers();
        summary_->hide();
        progress_->setValue(0);
        reference_warnings_.clear();
        SetStatus({});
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
        reference_warnings_ = CheckInputs(form, state_.value("form_fingerprints").toObject(),
            &checked, true).messages;
        const QJsonObject result = state_.value("published_result").toObject();
        if (!result.isEmpty()) {
            const QJsonObject run = PublishedRun(state_);
            const QJsonObject request = run.value("request").toObject();
            const InputIssues published_issues = CheckInputs(request,
                run.value("input_fingerprints").toObject(), &checked, true);
            reference_warnings_.append(published_issues.messages);
            published_files_changed_ = !published_issues.messages.isEmpty();
            const QString product = published_issues.classification_available
                ? request.value("product_tiff").toString() : QString();
            QVector<sampling::Sample> samples;
            ResultSamples(result, &samples);
            const bool has_preview = DisplayResult(result, samples, product);
            if (!has_preview && published_issues.classification_available) {
                reference_warnings_.append(tr("土地覆盖分类图预览不可用：%1")
                    .arg(QDir::toNativeSeparators(product)));
            }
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
            progress_->setValue(event.value("percent").toInt());
            SetStatus(remote_sampling_validator_internal::Seed47ProgressText(event));
        });
        connect(process_, &sampling::Seed47Process::Finished, this, &Seed47Page::HandleFinished);
    }

private:
    using TextField = std::pair<const char*, QLineEdit*>;
    std::array<TextField, 11> TextFields() const {
        return {{{"product_tiff", product_}, {"spectral_tiff", spectral_}, {"model_dir", model_dir_},
            {"year", year_}, {"gee_project", gee_project_}, {"seed", seed_}, {"budget", budget_},
            {"t_low", low_}, {"t_review", review_}, {"low_ratio", low_ratio_}, {"medium_ratio", medium_ratio_}}};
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
        form.insert("legend", legend_->toPlainText());
        form.insert("review_mode", mode_->currentData().toString());
        return form;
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

        published_files_changed_ = false;
        state_.insert("published_result", result);
        ResetReviewAndReport();
        FinishRun("succeeded", message, result.value("run_id"));
        RefreshButtons();
        reference_warnings_.clear();
        progress_->setValue(100);
        if (DisplayResult(result, samples, request.value("product_tiff").toString())) {
            SetStatus(tr("评估样点已生成。"), UiTheme::FeedbackState::kSuccess);
        } else {
            SetStatus(tr("评估样点已生成。分类图预览不可用，地图已显示样点。"),
                UiTheme::FeedbackState::kWarning);
        }
    }

    static QLineEdit* AddField(QFormLayout* form, const QString& label, const char* object_name) {
        auto* field = new QLineEdit();
        field->setObjectName(QString::fromLatin1(object_name));
        form->addRow(label, field);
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
            const QString path = folder
                ? QFileDialog::getExistingDirectory(this, title, field->text())
                : QFileDialog::getOpenFileName(this, title, field->text(), tr("GeoTIFF (*.tif *.tiff)"));
            if (!path.isEmpty()) {
                field->setText(QDir::toNativeSeparators(path));
            }
        });
        return field;
    }

    // Normalize numeric fields, paths and legends with the same parser used
    // at submission. Review settings and the offline GEE field do not draw points.
    bool MatchesSamplingForm(const QJsonObject& saved) {
        QScopedValueRollback<bool> comparing(comparing_, true);
        QJsonObject current;
        if (!ReadRequest(&current, false)) return false;
        for (const auto* key : {"product_tiff", "spectral_tiff", "model_dir"}) {
            if (QFileInfo(current.value(key).toString()) != QFileInfo(saved.value(key).toString())) return false;
        }
        for (const auto* key : {"year", "seed", "budget", "legend", "legend_codes"}) {
            if (current.value(key) != saved.value(key)) return false;
        }
        return true;
    }

    bool MatchesPlan(const QJsonObject& plan) {
        QScopedValueRollback<bool> comparing(comparing_, true);
        QJsonObject parameters;
        return ReadReviewParameters(&parameters) && parameters == plan.value("parameters").toObject();
    }

    void RefreshButtons() {
        const bool running = process_ != nullptr && process_->IsRunning();
        const bool available = !running && !IsBusy();
        start_->setEnabled(process_ != nullptr && available);
        cancel_->setEnabled(running && owns_run_);
        const auto request = PublishedRun(state_).value("request").toObject();
        const auto review = state_.value("review").toObject();
        const auto plan = review.value("plan").toObject();
        const bool matches = !request.isEmpty() && MatchesSamplingForm(request);
        const bool same_plan = !plan.isEmpty() && MatchesPlan(plan);
        export_->setEnabled(available && matches);
        import_->setEnabled(available && matches && same_plan);
        report_->setEnabled(import_->isEnabled() && review.value("status") == QJsonValue("interpreted")
            && review.contains("interpretation"));
        if (!request.isEmpty()) {
            const auto result = state_.value("published_result").toObject();
            QString text = tr("%1 年 · %2 个样点 · %3 个原抽样层")
                .arg(request.value("year").toInt()).arg(result.value("points").toArray().size())
                .arg(result.value("layers").toArray().size());
            if (!matches || published_files_changed_) {
                text += tr("\n输入已变化，地图和报告仍对应上次评估。");
            } else if (!plan.isEmpty() && !same_plan) {
                text += tr("\n核验设置已修改，解译和报告仍对应上次导出的名单。");
            }
            summary_->setText(text);
            summary_->setToolTip(tr("分类图：%1\n光谱：%2\n模型：%3")
                .arg(request.value("product_tiff").toString(), request.value("spectral_tiff").toString(),
                     request.value("model_dir").toString()));
            UiTheme::SetFeedbackState(summary_, !matches || published_files_changed_ || (!plan.isEmpty() && !same_plan)
                ? UiTheme::FeedbackState::kWarning : UiTheme::FeedbackState::kNone);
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

    bool ReadLegend(QJsonArray* codes, QJsonArray* legend) {
        const QStringList lines = legend_->toPlainText().split('\n');
        QSet<qint64> used;
        for (int i = 0; i < lines.size(); ++i) {
            const QString line = lines.at(i).trimmed();
            if (line.isEmpty()) {
                continue;
            }
            const int separator = line.indexOf('=');
            bool code_ok = false;
            const qint64 code = line.left(separator).trimmed().toLongLong(&code_ok);
            const QString name = line.mid(separator + 1).trimmed();
            if (separator < 0 || !code_ok || name.isEmpty()
                || code < -kMaxSeed47JsonInteger || code > kMaxSeed47JsonInteger) {
                return Invalid(legend_, tr("图例第 %1 行需要 %2 到 %3 之间的整数编码和类别名称，格式为 编码=类别名称。")
                    .arg(i + 1).arg(-kMaxSeed47JsonInteger).arg(kMaxSeed47JsonInteger));
            }
            if (used.contains(code)) {
                return Invalid(legend_, tr("图例第 %1 行的类别编码 %2 重复。").arg(i + 1).arg(code));
            }
            used.insert(code);
            codes->append(QJsonValue(code));
            legend->append(QJsonObject{{"code", QJsonValue(code)}, {"name", name}});
        }
        if (codes->isEmpty()) {
            return Invalid(legend_, tr("请至少填写一条产品图例。"));
        }
        return true;
    }

    bool ReadRequest(QJsonObject* request, bool include_review = true) {
        const QString product = ReadableTiff(product_);
        if (product.isEmpty()) {
            return Invalid(product_, tr("请选择可读取的土地覆盖分类图（GeoTIFF）。"));
        }
        const QString spectral = ReadableTiff(spectral_);
        if (spectral.isEmpty()) {
            return Invalid(spectral_, tr("请选择可读取的 24 波段光谱影像（GeoTIFF）。"));
        }
        const QFileInfo model_dir(model_dir_->text().trimmed());
        if (!model_dir.isDir() || !QFileInfo(QDir(model_dir.absoluteFilePath()).filePath("manifest.json")).isFile()) {
            return Invalid(model_dir_, tr("请选择含 manifest.json 的评估模型目录。"));
        }
        const QString year_text = year_->text().trimmed();
        bool year_ok = false;
        const int year = year_text.toInt(&year_ok);
        if (!year_ok || year <= 0 || year_text != QString::number(year).rightJustified(4, '0')
            || year_text.size() != 4) {
            return Invalid(year_, tr("请输入四位产品年份。"));
        }

        QJsonArray codes;
        QJsonArray legend;
        if (!ReadLegend(&codes, &legend)) {
            return false;
        }

        bool seed_ok = false;
        const qint64 seed = seed_->text().trimmed().toLongLong(&seed_ok);
        if (!seed_ok || seed < 0 || seed > kMaxSeed47JsonInteger) {
            return Invalid(seed_, tr("抽样种子须为 0 至 %1 之间的整数。")
                .arg(kMaxSeed47JsonInteger));
        }
        bool budget_ok = false;
        const int budget = budget_->text().trimmed().toInt(&budget_ok);
        if (!budget_ok || budget < 1 || budget > kMaxSeed47Budget) {
            return Invalid(budget_, tr("目标样点数须为 1 至 %1 之间的整数。").arg(kMaxSeed47Budget));
        }

        if (include_review && !ReadReviewParameters(request)) {
            return false;
        }
        request->insert("protocol_version", 1);
        request->insert("operation", "sample_local");
        request->insert("job_id", job_id_);
        request->insert("product_tiff", product);
        request->insert("spectral_tiff", spectral);
        request->insert("model_dir", model_dir.absoluteFilePath());
        request->insert("year", year);
        request->insert("legend_codes", codes);
        request->insert("legend", legend);
        request->insert("seed", QJsonValue(seed));
        request->insert("budget", budget);
        request->insert("gee_project", gee_project_->text().trimmed());
        return true;
    }

    bool ReadReviewParameters(QJsonObject* parameters) {
        double t_low = 0.0;
        double t_review = 0.0;
        if (!ParseRatio(low_, &t_low)) {
            return Invalid(low_, tr("低风险上限须在 0 到 1 之间。"));
        }
        if (!ParseRatio(review_, &t_review) || t_low >= t_review) {
            return Invalid(review_, tr("中风险上限须大于低风险上限，且不大于 1。"));
        }
        const QString review_mode = mode_->currentData().toString();
        *parameters = QJsonObject{{"t_low", t_low}, {"t_review", t_review}, {"review_mode", review_mode}};
        if (review_mode == "random") {
            double low_ratio = 0.0;
            double medium_ratio = 0.0;
            if (!ParseRatio(low_ratio_, &low_ratio)) {
                return Invalid(low_ratio_, tr("低风险核验比例须在 0 到 1 之间。"));
            }
            if (!ParseRatio(medium_ratio_, &medium_ratio)) {
                return Invalid(medium_ratio_, tr("中风险核验比例须在 0 到 1 之间。"));
            }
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
            return;
        }
        QHash<QString, int> counts;
        int required = 0;
        for (const QJsonValue& value : plan.value("cells").toArray()) {
            const QJsonObject cell = value.toObject();
            counts[cell.value("review_group").toString()] += cell.value("m").toInt();
            required += cell.value("k").toInt();
        }
        QString summary = tr("样点解译包：低风险 %1 点，中风险 %2 点，高风险 %3 点，必填 %4 点")
            .arg(counts.value("low")).arg(counts.value("medium")).arg(counts.value("high")).arg(required);
        const QJsonObject interpretation = review.value("interpretation").toObject();
        if (!interpretation.isEmpty()) {
            summary += tr("\n已回填 %1/%2 点（%3）").arg(interpretation.value("labelled").toInt())
                .arg(plan.value("points").toArray().size())
                .arg(interpretation.value("mode").toString() == "full" ? tr("全量核验") : tr("分层随机核验名单"));
        }
        review_summary_->setText(summary);
        review_summary_->show();
    }

    enum class ReviewOperation { Export, Import, Accuracy };

    struct ReviewJob {
        QTemporaryDir directory{QDir::temp().filePath("seed47-review-XXXXXX")};
        ReviewOperation operation = ReviewOperation::Export;
        QString path;
        QString run_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        QJsonObject parameters;
        QString report_inputs_id;
    };

    void ExportReview() {
        QJsonObject parameters;
        if (!export_->isEnabled() || !ReadReviewParameters(&parameters)) {
            return;
        }
        const QJsonObject review = state_.value("review").toObject();
        const auto plan = review.value("plan").toObject();
        if (!plan.isEmpty() && plan.value("parameters").toObject() != parameters
            && !ConfirmReplacement(false)) return;
        QFileDialog dialog(this, tr("保存样点解译包"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setFileMode(QFileDialog::AnyFile);
        dialog.setNameFilter(tr("样点解译包 (*.zip)"));
        dialog.setDefaultSuffix("zip");
        dialog.selectFile(review.value("last_export_path").toString("sample_package.zip"));
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        const QString target = dialog.selectedFiles().constFirst();
        if (!target.endsWith(".zip", Qt::CaseInsensitive)) {
            SetStatus(tr("样点解译包文件名须以 .zip 结尾。"), UiTheme::FeedbackState::kError);
            return;
        }
        StartReviewJob(ReviewOperation::Export, target, parameters);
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

    void StartReviewJob(ReviewOperation operation, const QString& path, const QJsonObject& parameters) {
        RefreshButtons();
        if (!export_->isEnabled() || (operation != ReviewOperation::Export && !import_->isEnabled())) return;
        const auto run = PublishedRun(state_);
        QHash<QString, QString> checked;
        const auto issues = CheckInputs(run.value("request").toObject(),
            run.value("input_fingerprints").toObject(), &checked, true);
        published_files_changed_ = !issues.messages.isEmpty();
        RefreshButtons();
        if (published_files_changed_) {
            SetStatus(issues.messages.first() + tr("。请恢复原文件或重新抽样。"), UiTheme::FeedbackState::kWarning);
            return;
        }
        const QString worker = RuntimePath("SEED47_WORKER", "python/seed47/worker.py");
        if (!QFileInfo(worker).isFile()) {
            SetStatus(tr("找不到评估程序：%1").arg(QDir::toNativeSeparators(worker)),
                UiTheme::FeedbackState::kError);
            return;
        }
        auto job = std::make_unique<ReviewJob>();
        if (!job->directory.isValid()) {
            SetStatus(tr("无法创建评估临时目录：%1").arg(job->directory.errorString()),
                UiTheme::FeedbackState::kError);
            return;
        }
        job->operation = operation;
        job->path = path;
        job->parameters = parameters;
        const bool importing = operation == ReviewOperation::Import;
        const bool reporting = operation == ReviewOperation::Accuracy;
        const QDir directory(job->directory.path());
        const QJsonObject result = state_.value("published_result").toObject();
        const QJsonObject review = state_.value("review").toObject();
        const QJsonObject published_run = PublishedRun(state_);
        const QJsonObject sampling = published_run.value("request").toObject();
        QJsonObject request{
            {"protocol_version", 1}, {"operation", reporting ? "generate_accuracy" : importing ? "import_review" : "export_review"},
            {"job_id", result.value("job_id")}, {"run_id", job->run_id},
            {"output_dir", directory.filePath("output")}, {"sample_result", result},
            {"saved_plan", review.value("plan").toObject()}, {"legend", sampling.value("legend")},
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
            SetStatus(tr("无法保存评估请求：%1").arg(request_file.errorString()), UiTheme::FeedbackState::kError);
            return;
        }

        active_review_ = std::move(job);
        RefreshButtons();
        SetStatus(reporting ? tr("正在计算面积加权精度…")
            : importing ? tr("正在校验解译工作簿…") : tr("正在生成样点解译包…"));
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
            return;
        }

        const QDir output(QDir(job->directory.path()).filePath("output"));
        QFile result_file(output.filePath("result.json"));
        QJsonObject response;
        if (result_file.open(QIODevice::ReadOnly)) {
            response = QJsonDocument::fromJson(result_file.readAll()).object();
        }
        const QJsonObject published = state_.value("published_result").toObject();
        if (response.value("protocol_version").toInt() != 1 || response.value("run_id").toString() != job->run_id
            || response.value("job_id") != published.value("job_id")) {
            SetStatus(tr("评估结果与当前任务不一致。"), UiTheme::FeedbackState::kError);
            return;
        }
        if (reporting) {
            FinishAccuracy(*job, response, published, output);
        } else if (importing) {
            FinishImport(*job, response);
        } else {
            FinishExport(*job, response, published, output);
        }
    }

    void FinishExport(const ReviewJob& job, const QJsonObject& response, const QJsonObject& published,
        const QDir& output) {
        const QJsonObject plan = response.value("review_plan").toObject();
        QJsonObject review = state_.value("review").toObject();
        const QJsonObject previous = review.value("plan").toObject();
        if (response.value("package").toString() != "sample_package.zip"
            || plan.value("parameters").toObject() != job.parameters || !ValidReviewPlan(plan, published)
            || (previous.value("parameters").toObject() == job.parameters && previous != plan)) {
            SetStatus(tr("样点解译包与当前任务或核验名单不一致。"), UiTheme::FeedbackState::kError);
            return;
        }
        QString error;
        if (!SaveGeneratedFile(output.filePath("sample_package.zip"), job.path, "PK\x03\x04", &error)) {
            SetStatus(error, UiTheme::FeedbackState::kError);
            return;
        }
        if (previous != plan) {
            review = QJsonObject{{"status", "exported"}, {"plan", plan}};
            state_.insert("report", QJsonObject{{"status", "not_started"}});
        }
        review.insert("last_export_path", job.path);
        review.insert("exported_at", NowUtc());
        state_.insert("review", review);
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
        const QJsonObject fingerprints = FingerprintInputs(request);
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

    bool DisplayResult(const QJsonObject& result, const QVector<sampling::Sample>& samples,
        const QString& product_path) {
        sampling::RasterReader raster;
        const bool has_preview = !product_path.isEmpty() && raster.Open(product_path).ok
            && MatchesEvaluationGrid(raster.info(), result.value("grid").toObject())
            && map_->SetRasterLayer(raster.display_data());
        if (!has_preview) {
            map_->ClearLayer(MapLayerType::kClassificationMap);
        }
        map_->SetSamplePoints(samples);
        map_->SetActiveLayer(MapLayerType::kSamplePoints);
        map_->FitToVisibleLayers();

        RefreshButtons();
        summary_->show();
        return has_preview;
    }

    MapCanvas* map_;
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
    QPlainTextEdit* legend_ = nullptr;
    QLineEdit* seed_ = nullptr;
    QLineEdit* budget_ = nullptr;
    QLineEdit* low_ = nullptr;
    QLineEdit* review_ = nullptr;
    QComboBox* mode_ = nullptr;
    QLineEdit* low_ratio_ = nullptr;
    QLineEdit* medium_ratio_ = nullptr;
    QPushButton* start_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* export_ = nullptr;
    QPushButton* import_ = nullptr;
    QPushButton* report_ = nullptr;
    QLabel* report_status_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* review_summary_ = nullptr;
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
    if (stage == "sample_local") return QObject::tr("正在计算误分类风险并生成评估样点…");
    if (stage == "b_risk") return QObject::tr("正在计算误分类风险…");
    if (stage == "ppo_sampling") return QObject::tr("正在生成评估样点…");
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
            || request.value("operation").toString() != "sample_local"
            || seed < 0 || std::trunc(seed) != seed
            || budget < 1 || budget > kMaxSeed47Budget
            || request.value("year").toInt() < 1 || request.value("year").toInt() > 9999
            || request.value("legend_codes").toArray().isEmpty()
            || !IsRatio(t_low) || !IsRatio(t_review) || t_low.toDouble() >= t_review.toDouble()
            || (review_mode != "full" && review_mode != "random")
            || (review_mode == "random" && (!IsRatio(ratios.value("low")) || !IsRatio(ratios.value("medium"))))
            || !run.value("input_fingerprints").isObject()) {
            return QObject::tr("土地覆盖精度评估工程第 %1 条运行记录无效。").arg(index + 1);
        }
        const QJsonObject fingerprints = run.value("input_fingerprints").toObject();
        for (const auto* key : {"product_tiff", "spectral_tiff", "model_dir"}) {
            if (!QDir::isAbsolutePath(request.value(key).toString())) {
                return QObject::tr("土地覆盖精度评估工程第 %1 条运行记录的输入路径无效。").arg(index + 1);
            }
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
    if (last_success.isEmpty() && published.isUndefined() && !has_review) {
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
    page->busy_changed = [this] { UpdateBatchButtons(); };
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
