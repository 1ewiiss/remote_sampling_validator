#include "src/ui/remote_sampling_validator.h"

#include <array>
#include <cmath>

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QStandardPaths>
#include <QTabWidget>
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
    explicit Seed47Page(MapCanvas* map, QWidget* parent)
        : QWidget(parent), map_(map), job_id_(QUuid::createUuid().toString(QUuid::WithoutBraces)) {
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
        product_ = AddPath(input_form, tr("分类 TIFF"), "seed47_product", false);
        spectral_ = AddPath(input_form, tr("本地 24 波段光谱"), "seed47_spectral", false);
        spectral_->setToolTip(tr("使用与分类 TIFF 对齐的光谱栅格，按 S1–S4 季度排列波段。"));
        model_dir_ = AddPath(input_form, tr("模型目录"), "seed47_model_dir", true);
        model_dir_->setText(qEnvironmentVariable("SEED47_MODEL_DIR"));
        year_ = AddField(input_form, tr("产品年份"), "seed47_year");
        year_->setPlaceholderText(tr("四位年份"));
        gee_project_ = AddField(input_form, tr("GEE 项目 ID"), "seed47_gee_project");
        gee_project_->setPlaceholderText(tr("本地运行可留空"));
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
        budget_ = AddField(parameter_form, tr("样点预算"), "seed47_budget");
        budget_->setPlaceholderText(tr("1–%1").arg(kMaxSeed47Budget));
        low_ = AddField(parameter_form, tr("低风险阈值"), "seed47_low");
        review_ = AddField(parameter_form, tr("高风险阈值"), "seed47_review");
        low_->setPlaceholderText(tr("0–1"));
        review_->setPlaceholderText(tr("大于低风险阈值"));
        mode_ = new QComboBox(parameters);
        mode_->setObjectName("seed47_review_mode");
        mode_->addItem(tr("全量核验"), "full");
        mode_->addItem(tr("随机核验"), "random");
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

        auto* controls = new QHBoxLayout();
        start_ = new QPushButton(tr("运行本地评估"), this);
        start_->setObjectName("seed47_start");
        start_->setEnabled(false);
        UiTheme::SetControlRole(start_, UiTheme::ControlRole::kPrimary);
        cancel_ = new QPushButton(tr("取消"), this);
        cancel_->setObjectName("seed47_cancel");
        cancel_->setEnabled(false);
        controls->addWidget(start_);
        controls->addWidget(cancel_);
        controls->addStretch();
        layout->addLayout(controls);

        progress_ = new QProgressBar(this);
        progress_->setObjectName("seed47_progress");
        progress_->setAccessibleName(tr("Seed 47 运行进度"));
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
        status_->setWordWrap(true);
        status_->setTextFormat(Qt::PlainText);
        layout->addWidget(status_);
        summary_ = new QLabel(this);
        summary_->setObjectName("seed47_map_summary");
        summary_->setWordWrap(true);
        summary_->hide();
        UiTheme::SetTextRole(summary_, UiTheme::TextRole::kSecondary);
        layout->addWidget(summary_);

        connect(start_, &QPushButton::clicked, this, [this] { Start(); });
        connect(cancel_, &QPushButton::clicked, this, [this] {
            cancel_->setEnabled(false);
            SetStatus(tr("正在取消本地评估…"));
            process_->Cancel();
        });
    }

    void Bind(sampling::Seed47Process* process) {
        if (process == nullptr) {
            SetStatus(tr("Seed 47 进程接口不可用。"), UiTheme::FeedbackState::kError);
            return;
        }
        process_ = process;
        RefreshButtons();
        connect(process_, &sampling::Seed47Process::Progress, this, [this](const QJsonObject& event) {
            if (!owns_run_) {
                RefreshButtons();
                return;
            }

            progress_->setValue(event.value("percent").toInt());
            const QString stage = event.value("stage").toString();
            if (event.value("status").toString() == "succeeded") {
                SetStatus(tr("正在校验抽样结果…"));
            } else if (stage == "prepare") {
                SetStatus(tr("正在准备本地评估…"));
            } else if (stage == "sample_local") {
                SetStatus(tr("正在计算 B 风险并进行 PPO 抽样…"));
            } else if (stage == "write_result") {
                SetStatus(tr("正在写入抽样结果…"));
            }
        });
        connect(process_, &sampling::Seed47Process::Finished, this,
            [this](sampling::Seed47Process::Outcome outcome, const QString& message) {
                const bool from_page = owns_run_;
                owns_run_ = false;
                RefreshButtons();
                if (!from_page) {
                    return;
                }

                using Outcome = sampling::Seed47Process::Outcome;
                if (outcome == Outcome::Succeeded) {
                    progress_->setValue(100);
                    DisplayResult(process_->LastResult());
                } else if (outcome == Outcome::Cancelled) {
                    SetStatus(tr("本地评估已取消。"));
                } else {
                    SetStatus(message, UiTheme::FeedbackState::kError);
                }
            });
    }

private:
    static QLineEdit* AddField(QFormLayout* form, const QString& label, const char* object_name) {
        auto* field = new QLineEdit();
        field->setObjectName(QString::fromLatin1(object_name));
        form->addRow(label, field);
        return field;
    }

    QLineEdit* AddPath(QFormLayout* form, const QString& label, const char* object_name, bool folder) {
        auto* row = new QWidget();
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* field = new QLineEdit(row);
        field->setObjectName(QString::fromLatin1(object_name));
        row->setFocusProxy(field);
        auto* browse = new QPushButton(tr("浏览…"), row);
        browse->setAccessibleName(tr("浏览%1").arg(label));
        layout->addWidget(field, 1);
        layout->addWidget(browse);
        form->addRow(label, row);

        connect(browse, &QPushButton::clicked, this, [this, field, label, folder] {
            const QString path = folder
                ? QFileDialog::getExistingDirectory(this, label, field->text())
                : QFileDialog::getOpenFileName(this, label, field->text(), tr("GeoTIFF (*.tif *.tiff)"));
            if (!path.isEmpty()) {
                field->setText(QDir::toNativeSeparators(path));
            }
        });
        return field;
    }

    void RefreshButtons() {
        const bool running = process_->IsRunning();
        start_->setEnabled(!running);
        cancel_->setEnabled(running && owns_run_);
    }

    void SetStatus(const QString& message, UiTheme::FeedbackState state = UiTheme::FeedbackState::kNone) {
        status_->setText(message.section('\n', 0, 2));
        status_->setToolTip(message.contains('\n')
            ? "<pre>" + message.toHtmlEscaped() + "</pre>" : QString());
        UiTheme::SetFeedbackState(status_, state);
    }

    bool Invalid(QWidget* field, const QString& message) {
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
            if (separator < 0 || !code_ok || name.isEmpty()) {
                return Invalid(legend_, tr("图例第 %1 行需要整数编码和类别名称，格式为 编码=类别名称。").arg(i + 1));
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

    bool ReadRequest(QJsonObject* request) {
        const QString product = ReadableTiff(product_);
        if (product.isEmpty()) {
            return Invalid(product_, tr("请选择可读取的分类 TIFF。"));
        }
        const QString spectral = ReadableTiff(spectral_);
        if (spectral.isEmpty()) {
            return Invalid(spectral_, tr("请选择可读取的本地 24 波段光谱 TIFF。"));
        }
        const QFileInfo model_dir(model_dir_->text().trimmed());
        if (!model_dir.isDir() || !QFileInfo(QDir(model_dir.absoluteFilePath()).filePath("manifest.json")).isFile()) {
            return Invalid(model_dir_, tr("请选择含 manifest.json 的 Seed 47 模型目录。"));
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
        if (!seed_ok || seed < 0) {
            return Invalid(seed_, tr("抽样种子须为 0 至 9223372036854775807 之间的整数。"));
        }
        bool budget_ok = false;
        const int budget = budget_->text().trimmed().toInt(&budget_ok);
        if (!budget_ok || budget < 1 || budget > kMaxSeed47Budget) {
            return Invalid(budget_, tr("样点预算须为 1 至 %1 之间的整数。").arg(kMaxSeed47Budget));
        }

        double t_low = 0.0;
        double t_review = 0.0;
        if (!ParseRatio(low_, &t_low)) {
            return Invalid(low_, tr("低风险阈值须在 0 到 1 之间。"));
        }
        if (!ParseRatio(review_, &t_review) || t_low >= t_review) {
            return Invalid(review_, tr("高风险阈值须大于低风险阈值，且不大于 1。"));
        }

        const QString review_mode = mode_->currentData().toString();
        *request = QJsonObject{
            {"protocol_version", 1}, {"operation", "sample_local"}, {"job_id", job_id_},
            {"product_tiff", product}, {"spectral_tiff", spectral}, {"model_dir", model_dir.absoluteFilePath()},
            {"year", year}, {"legend_codes", codes}, {"legend", legend},
            {"seed", QJsonValue(seed)}, {"budget", budget}, {"gee_project", gee_project_->text().trimmed()},
            {"t_low", t_low}, {"t_review", t_review}, {"review_mode", review_mode},
        };
        if (review_mode == "random") {
            double low_ratio = 0.0;
            double medium_ratio = 0.0;
            if (!ParseRatio(low_ratio_, &low_ratio)) {
                return Invalid(low_ratio_, tr("低风险核验比例须在 0 到 1 之间。"));
            }
            if (!ParseRatio(medium_ratio_, &medium_ratio)) {
                return Invalid(medium_ratio_, tr("中风险核验比例须在 0 到 1 之间。"));
            }
            request->insert("review_ratios", QJsonObject{{"low", low_ratio}, {"medium", medium_ratio}});
        }
        return true;
    }

    void Start() {
        QJsonObject request;
        if (!ReadRequest(&request)) {
            return;
        }
        if (process_->IsRunning()) {
            SetStatus(tr("已有 Seed 47 运行正在进行。"), UiTheme::FeedbackState::kWarning);
            RefreshButtons();
            return;
        }
        product_path_ = request.value("product_tiff").toString();
        const QString app_data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        const sampling::Seed47RunRequest options{
            RuntimePath("SEED47_PYTHON", "out/seed47-python310/python.exe"),
            RuntimePath("SEED47_WORKER", "python/seed47/worker.py"),
            QFileInfo(product_path_).absolutePath(),
            app_data.isEmpty() ? QString() : QDir(app_data).filePath("seed47/runs"),
            request,
        };
        owns_run_ = true;
        progress_->setValue(0);
        SetStatus(tr("正在启动本地评估…"));
        const QString error = process_->Start(options);
        if (!error.isEmpty()) {
            owns_run_ = false;
            SetStatus(error, UiTheme::FeedbackState::kError);
        }
        RefreshButtons();
    }

    void DisplayResult(const QJsonObject& result) {
        const QJsonObject grid = result.value("grid").toObject();
        const QJsonArray t = grid.value("transform").toArray();
        const QTransform pixel_to_map(t[0].toDouble(), t[3].toDouble(), t[1].toDouble(),
            t[4].toDouble(), t[2].toDouble(), t[5].toDouble());
        const QJsonArray points = result.value("points").toArray();
        QVector<sampling::Sample> samples;
        samples.reserve(points.size());
        for (const QJsonValue value : points) {
            const QJsonObject point = value.toObject();
            const QPointF xy = pixel_to_map.map(
                QPointF(point.value("col").toInt() + 0.5, point.value("row").toInt() + 0.5));
            if (!std::isfinite(xy.x()) || !std::isfinite(xy.y())) {
                SetStatus(tr("结果的像元中心超出地图可显示范围。"), UiTheme::FeedbackState::kError);
                return;
            }
            sampling::Sample sample;
            sample.sample_id = point.value("rank").toInt();
            sample.x = xy.x();
            sample.y = xy.y();
            samples.push_back(sample);
        }

        sampling::RasterReader raster;
        const auto opened = raster.Open(product_path_);
        const bool has_preview = opened.ok && MatchesEvaluationGrid(raster.info(), grid)
            && map_->SetRasterLayer(raster.display_data());
        if (!has_preview) {
            map_->ClearLayer(MapLayerType::kClassificationMap);
        }
        map_->SetSamplePoints(samples);
        map_->SetActiveLayer(MapLayerType::kSamplePoints);
        map_->FitToVisibleLayers();

        summary_->setText(tr("地图显示 %1 个样点 · %2 个原抽样层")
            .arg(samples.size()).arg(result.value("layers").toArray().size()));
        summary_->show();
        if (has_preview) {
            SetStatus(tr("本地评估已完成。"), UiTheme::FeedbackState::kSuccess);
        } else {
            SetStatus(tr("本地评估已完成。分类图预览不可用，地图已显示样点。"),
                UiTheme::FeedbackState::kWarning);
        }
    }

    MapCanvas* map_;
    const QString job_id_;
    QString product_path_;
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
    QProgressBar* progress_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* summary_ = nullptr;
};

}  // namespace

int RemoteSamplingValidator::CreateSeed47Page(MapCanvas* map) {
    auto* page = new Seed47Page(map, task_tab_widget_);
    // The window creates the shared QProcess controller after its central area.
    QTimer::singleShot(0, page, [this, page] { page->Bind(findChild<sampling::Seed47Process*>()); });
    return task_tab_widget_->addTab(page, tr("Seed 47 评估"));
}
