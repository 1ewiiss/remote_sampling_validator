#include "src/ui/remote_sampling_validator.h"
#include "src/ui/remote_sampling_validator_internal.h"
#include "src/ui/ui_theme.h"

#include "src/core/batch_job_runner.h"
#include "src/core/dataset_inspector.h"
#include "src/core/vector_batch_processor.h"
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include "src/core/raster_reader.h"

#include <QtCore/QDateTime>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QItemSelectionModel>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QAction>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QStyledItemDelegate>
#include <QtWidgets/QStyle>
#include <QtWidgets/QStyleOption>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QVBoxLayout>

using remote_sampling_validator_internal::kBatchTaskColumnCount;
using remote_sampling_validator_internal::kBatchTaskCompletionTimeColumn;
using remote_sampling_validator_internal::kBatchTaskErrorColumn;
using remote_sampling_validator_internal::kBatchTaskIdColumn;
using remote_sampling_validator_internal::kBatchTaskInputColumn;
using remote_sampling_validator_internal::kBatchTaskOutputColumn;
using remote_sampling_validator_internal::kBatchTaskProgressColumn;
using remote_sampling_validator_internal::kBatchTaskProgressRole;
using remote_sampling_validator_internal::kBatchTaskSampleCountColumn;
using remote_sampling_validator_internal::kBatchTaskStatusColumn;
using remote_sampling_validator_internal::kBatchTaskStatusRole;
using remote_sampling_validator_internal::kBatchTaskTypeColumn;

namespace {

constexpr int kBatchOperationRole = Qt::UserRole + 10;
constexpr int kBatchDatasetTypeRole = Qt::UserRole + 11;
constexpr int kBatchSourceCrsRole = Qt::UserRole + 12;
constexpr int kBatchTargetCrsRole = Qt::UserRole + 13;
constexpr int kBatchClipModeRole = Qt::UserRole + 14;
constexpr int kBatchStudyAreaRole = Qt::UserRole + 15;
constexpr int kBatchRasterContentRole = Qt::UserRole + 17;
constexpr int kBatchResamplingRole = Qt::UserRole + 16;

class BatchProgressDelegate final : public QStyledItemDelegate {
public:
    explicit BatchProgressDelegate(QObject* parent)
        : QStyledItemDelegate(parent) {}

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyleOptionViewItem item_option(option);
        initStyleOption(&item_option, index);
        item_option.text.clear();
        QStyle* const style = item_option.widget != nullptr
                                  ? item_option.widget->style()
                                  : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &item_option, painter,
                           item_option.widget);
        QStyleOptionProgressBar bar;
        bar.rect = option.rect.adjusted(6, 6, -6, -6);
        bar.minimum = 0;
        bar.maximum = 100;
        bar.progress = qBound(
            0, index.data(kBatchTaskProgressRole).toInt(), 100);
        bar.text = QStringLiteral("%1%").arg(bar.progress);
        bar.textVisible = true;
        bar.textAlignment = Qt::AlignCenter;
        style->drawControl(QStyle::CE_ProgressBar, &bar, painter,
                           item_option.widget);
    }
};

QIcon StatusIcon(const QWidget* widget, sampling::BatchJobStatus status) {
    QStyle::StandardPixmap pixmap = QStyle::SP_ArrowRight;
    switch (status) {
    case sampling::BatchJobStatus::kQueued:
        pixmap = QStyle::SP_ArrowRight;
        break;
    case sampling::BatchJobStatus::kRunning:
        pixmap = QStyle::SP_BrowserReload;
        break;
    case sampling::BatchJobStatus::kCompleted:
        pixmap = QStyle::SP_DialogApplyButton;
        break;
    case sampling::BatchJobStatus::kFailed:
        pixmap = QStyle::SP_MessageBoxCritical;
        break;
    case sampling::BatchJobStatus::kCancelled:
        pixmap = QStyle::SP_DialogCancelButton;
        break;
    }
    return widget->style()->standardIcon(pixmap, nullptr, widget);
}

QString OperationText(sampling::BatchOperation operation) {
    switch (operation) {
    case sampling::BatchOperation::kImport:
        return QCoreApplication::translate("RemoteSamplingValidator", "导入");
    case sampling::BatchOperation::kClip:
        return QCoreApplication::translate("RemoteSamplingValidator", "裁剪");
    case sampling::BatchOperation::kReproject:
        return QCoreApplication::translate("RemoteSamplingValidator", "重投影");
    case sampling::BatchOperation::kProcess:
        return QCoreApplication::translate("RemoteSamplingValidator", "处理");
    case sampling::BatchOperation::kSample:
        return QCoreApplication::translate("RemoteSamplingValidator", "抽样");
    case sampling::BatchOperation::kAccuracyReport:
        return QCoreApplication::translate(
            "RemoteSamplingValidator", "样本精度报告");
    }
    return QCoreApplication::translate("RemoteSamplingValidator", "未知");
}

QString OutputExtension(sampling::BatchDatasetType type) {
    switch (type) {
    case sampling::BatchDatasetType::kRaster: return QStringLiteral("tif");
    case sampling::BatchDatasetType::kVector: return QStringLiteral("gpkg");
    case sampling::BatchDatasetType::kCsv: return QStringLiteral("csv");
    }
    return QStringLiteral("dat");
}

QString EffectiveCrs(const QComboBox* combo) {
    if (combo == nullptr) {
        return QString();
    }
    const QString text = combo->currentText().trimmed();
    return text == QStringLiteral("Custom EPSG/WKT") ? QString() : text;
}

}  // namespace

void RemoteSamplingValidator::CreateBatchProcessingPage() {
    auto* scroll_area = new QScrollArea(task_tab_widget_);
    scroll_area->setObjectName(QStringLiteral("batch_processing_scroll_area"));
    scroll_area->setWidgetResizable(true);
    scroll_area->setFrameShape(QFrame::NoFrame);
    scroll_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* page = new QWidget(scroll_area);
    page->setObjectName(QStringLiteral("batch_processing_page"));
    scroll_area->setWidget(page);
    auto* page_layout = new QVBoxLayout(page);
    page_layout->setContentsMargins(12, 12, 12, 12);
    page_layout->setSpacing(8);

    auto* configuration_title = new QLabel(tr("批处理配置"), page);
    UiTheme::SetTextRole(configuration_title, UiTheme::TextRole::kSectionTitle);
    page_layout->addWidget(configuration_title);

    batch_configuration_widget_ = new QWidget(page);
    auto* form = new QFormLayout(batch_configuration_widget_);
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(7);

    batch_operation_combo_box_ = new QComboBox(batch_configuration_widget_);
    batch_operation_combo_box_->setObjectName("batch_operation_combo_box");
    for (int value = static_cast<int>(sampling::BatchOperation::kImport);
         value <= static_cast<int>(sampling::BatchOperation::kAccuracyReport);
         ++value) {
        const auto operation = static_cast<sampling::BatchOperation>(value);
        batch_operation_combo_box_->addItem(OperationText(operation), value);
    }

    batch_dataset_type_combo_box_ = new QComboBox(batch_configuration_widget_);
    batch_dataset_type_combo_box_->setObjectName("batch_dataset_type_combo_box");
    batch_dataset_type_combo_box_->addItem(
        tr("栅格"), static_cast<int>(sampling::BatchDatasetType::kRaster));
    batch_dataset_type_combo_box_->addItem(
        tr("矢量"), static_cast<int>(sampling::BatchDatasetType::kVector));
    batch_dataset_type_combo_box_->addItem(
        tr("CSV"), static_cast<int>(sampling::BatchDatasetType::kCsv));

    const QStringList crs_presets = {
        QStringLiteral("EPSG:4326"), QStringLiteral("EPSG:3857"),
        QStringLiteral("EPSG:4490"), QStringLiteral("Custom EPSG/WKT")};
    batch_source_crs_combo_box_ = new QComboBox(batch_configuration_widget_);
    batch_source_crs_combo_box_->setObjectName("batch_source_crs_combo_box");
    batch_source_crs_combo_box_->addItems(crs_presets);
    batch_source_crs_combo_box_->setEditable(true);
    batch_target_crs_combo_box_ = new QComboBox(batch_configuration_widget_);
    batch_target_crs_combo_box_->setObjectName("batch_target_crs_combo_box");
    batch_target_crs_combo_box_->addItems(crs_presets);
    batch_target_crs_combo_box_->setEditable(true);

    batch_clip_mode_combo_box_ = new QComboBox(batch_configuration_widget_);
    batch_clip_mode_combo_box_->setObjectName("batch_clip_mode_combo_box");
    batch_clip_mode_combo_box_->addItem(
        tr("不裁剪"), static_cast<int>(sampling::BatchClipMode::kNone));
    batch_clip_mode_combo_box_->addItem(
        tr("共享研究区"),
        static_cast<int>(sampling::BatchClipMode::kSharedStudyArea));
    batch_clip_mode_combo_box_->addItem(
        tr("按名称匹配研究区"),
        static_cast<int>(sampling::BatchClipMode::kMatchedStudyArea));

    batch_study_area_line_edit_ = new QLineEdit(batch_configuration_widget_);
    batch_study_area_line_edit_->setObjectName("batch_study_area_line_edit");
    browse_batch_study_area_button_ = new QPushButton(batch_configuration_widget_);
    browse_batch_study_area_button_->setObjectName(
        "browse_batch_study_area_button");
    browse_batch_study_area_button_->setIcon(
        style()->standardIcon(QStyle::SP_DirOpenIcon));
    browse_batch_study_area_button_->setToolTip(tr("选择研究区"));
    browse_batch_study_area_button_->setFixedSize(34, 30);
    auto* study_area_row = new QWidget(batch_configuration_widget_);
    auto* study_area_layout = new QHBoxLayout(study_area_row);
    study_area_layout->setContentsMargins(0, 0, 0, 0);
    study_area_layout->addWidget(batch_study_area_line_edit_, 1);
    study_area_layout->addWidget(browse_batch_study_area_button_);

    batch_output_directory_line_edit_ = new QLineEdit(batch_configuration_widget_);
    batch_output_directory_line_edit_->setObjectName(
        "batch_output_directory_line_edit");
    browse_batch_output_directory_button_ =
        new QPushButton(batch_configuration_widget_);
    browse_batch_output_directory_button_->setObjectName(
        "browse_batch_output_directory_button");
    browse_batch_output_directory_button_->setIcon(
        style()->standardIcon(QStyle::SP_DirOpenIcon));
    browse_batch_output_directory_button_->setToolTip(
        tr("选择输出目录"));
    browse_batch_output_directory_button_->setFixedSize(34, 30);
    auto* output_row = new QWidget(batch_configuration_widget_);
    auto* output_layout = new QHBoxLayout(output_row);
    output_layout->setContentsMargins(0, 0, 0, 0);
    output_layout->addWidget(batch_output_directory_line_edit_, 1);
    output_layout->addWidget(browse_batch_output_directory_button_);

    batch_concurrency_spin_box_ = new QSpinBox(batch_configuration_widget_);
    batch_concurrency_spin_box_->setObjectName("batch_concurrency_spin_box");
    batch_concurrency_spin_box_->setRange(1, 8);
    batch_concurrency_spin_box_->setFixedWidth(90);

    batch_raster_content_combo_box_ = new QComboBox(batch_configuration_widget_);
    batch_raster_content_combo_box_->setObjectName("batch_raster_content_combo_box");
    batch_raster_content_combo_box_->addItem(
        tr("分类栅格"), static_cast<int>(sampling::RasterContentType::kClassification));
    batch_raster_content_combo_box_->addItem(
        tr("连续栅格"), static_cast<int>(sampling::RasterContentType::kContinuous));
    batch_source_crs_combo_box_->setToolTip(tr("仅 CSV 需要指定源坐标系。栅格和矢量使用文件自带的坐标系。"));
    connect(batch_raster_content_combo_box_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &RemoteSamplingValidator::UpdateBatchOperationControls);
    batch_resampling_combo_box_ = new QComboBox(batch_configuration_widget_);
    batch_resampling_combo_box_->setObjectName("batch_resampling_combo_box");
    batch_resampling_combo_box_->addItem(
        tr("最近邻"),
        static_cast<int>(sampling::RasterResampling::kNearest));
    batch_resampling_combo_box_->addItem(
        tr("双线性"), static_cast<int>(sampling::RasterResampling::kBilinear));
    batch_resampling_combo_box_->addItem(
        tr("三次卷积"), static_cast<int>(sampling::RasterResampling::kCubic));

    form->addRow(tr("操作"), batch_operation_combo_box_);
    form->addRow(tr("数据类型"), batch_dataset_type_combo_box_);
    form->addRow(tr("源坐标系"), batch_source_crs_combo_box_);
    form->addRow(tr("目标坐标系"), batch_target_crs_combo_box_);
    form->addRow(tr("裁剪模式"), batch_clip_mode_combo_box_);
    form->addRow(tr("研究区"), study_area_row);
    form->addRow(tr("输出目录"), output_row);
    form->addRow(tr("并发数"), batch_concurrency_spin_box_);
    form->addRow(tr("栅格数据类型"), batch_raster_content_combo_box_);
    form->addRow(tr("重采样"), batch_resampling_combo_box_);
    page_layout->addWidget(batch_configuration_widget_);

    auto* edit_layout = new QHBoxLayout();
    add_batch_task_button_ = new QPushButton(tr("添加批处理输入…"), page);
    add_batch_task_button_->setObjectName("add_batch_task_button");
    add_batch_task_button_->setToolTip(tr("选择一个或多个输入文件，添加到批处理队列。"));
    UiTheme::SetControlRole(add_batch_task_button_, UiTheme::ControlRole::kSecondary);
    remove_batch_task_button_ = new QPushButton(page);
    remove_batch_task_button_->setObjectName("remove_batch_task_button");
    remove_batch_task_button_->setIcon(
        style()->standardIcon(QStyle::SP_TrashIcon));
    remove_batch_task_button_->setToolTip(tr("删除所选任务"));
    remove_batch_task_button_->setFixedSize(34, 30);
    clear_queued_batch_tasks_button_ = new QPushButton(tr("清空等待任务"), page);
    clear_queued_batch_tasks_button_->setObjectName(
        "clear_queued_batch_tasks_button");
    UiTheme::SetControlRole(clear_queued_batch_tasks_button_,
                            UiTheme::ControlRole::kDanger);
    edit_layout->addWidget(add_batch_task_button_);
    edit_layout->addWidget(remove_batch_task_button_);
    edit_layout->addStretch();
    edit_layout->addWidget(clear_queued_batch_tasks_button_);
    page_layout->addLayout(edit_layout);

    batch_task_table_widget_ = new QTableWidget(page);
    batch_task_table_widget_->setObjectName("batch_task_table_widget");
    batch_task_table_widget_->setColumnCount(kBatchTaskColumnCount);
    batch_task_table_widget_->setHorizontalHeaderLabels(
        {tr("ID"), tr("操作"), tr("输入"), tr("输出"), tr("状态"),
         tr("进度"), tr("已处理"), tr("完成时间"), tr("详情")});
    batch_task_table_widget_->setSelectionBehavior(QAbstractItemView::SelectRows);
    batch_task_table_widget_->setSelectionMode(QAbstractItemView::SingleSelection);
    batch_task_table_widget_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    batch_task_table_widget_->setMinimumHeight(230);
    batch_task_table_widget_->setItemDelegateForColumn(
        kBatchTaskProgressColumn,
        new BatchProgressDelegate(batch_task_table_widget_));
    QHeaderView* header = batch_task_table_widget_->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setSectionResizeMode(kBatchTaskInputColumn, QHeaderView::Stretch);
    header->setSectionResizeMode(kBatchTaskOutputColumn, QHeaderView::Stretch);
    batch_task_table_widget_->setColumnWidth(kBatchTaskIdColumn, 60);
    batch_task_table_widget_->setColumnWidth(kBatchTaskTypeColumn, 110);
    batch_task_table_widget_->setColumnWidth(kBatchTaskStatusColumn, 90);
    batch_task_table_widget_->setColumnWidth(kBatchTaskProgressColumn, 120);
    page_layout->addWidget(batch_task_table_widget_, 1);

    batch_summary_label_ = new QLabel(page);
    batch_summary_label_->setObjectName("batch_summary_label");
    batch_summary_label_->setWordWrap(true);
    UiTheme::SetTextRole(batch_summary_label_, UiTheme::TextRole::kSecondary);
    page_layout->addWidget(batch_summary_label_);
    batch_availability_label_ = new QLabel(page);
    batch_availability_label_->setObjectName("batch_availability_label");
    batch_availability_label_->setWordWrap(true);
    page_layout->addWidget(batch_availability_label_);

    auto* run_layout = new QHBoxLayout();
    show_batch_error_button_ = new QPushButton(tr("任务详情"), page);
    show_batch_error_button_->setObjectName("show_batch_error_button");
    retry_failed_batch_tasks_button_ = new QPushButton(page);
    retry_failed_batch_tasks_button_->setObjectName(
        "retry_failed_batch_tasks_button");
    retry_failed_batch_tasks_button_->setIcon(
        style()->standardIcon(QStyle::SP_BrowserReload));
    retry_failed_batch_tasks_button_->setAccessibleName(tr("重试失败和已取消的任务"));
    retry_failed_batch_tasks_button_->setToolTip(tr("按原参数重试失败和已取消的任务，不启动其他等待任务。"));
    retry_failed_batch_tasks_button_->setFixedSize(34, 30);
    cancel_batch_tasks_button_ = new QPushButton(page);
    cancel_batch_tasks_button_->setObjectName("cancel_batch_tasks_button");
    cancel_batch_tasks_button_->setIcon(
        style()->standardIcon(QStyle::SP_DialogCancelButton));
    cancel_batch_tasks_button_->setToolTip(tr("取消运行中的任务"));
    cancel_batch_tasks_button_->setFixedSize(34, 30);
    start_batch_tasks_button_ = new QPushButton(tr("开始批处理"), page);
    start_batch_tasks_button_->setObjectName("start_batch_tasks_button");
    start_batch_tasks_button_->setToolTip(tr("检查当前配置并运行队列中等待的任务。"));
    UiTheme::SetControlRole(start_batch_tasks_button_, UiTheme::ControlRole::kPrimary);
    run_layout->addWidget(show_batch_error_button_);
    run_layout->addStretch();
    run_layout->addWidget(retry_failed_batch_tasks_button_);
    run_layout->addWidget(cancel_batch_tasks_button_);
    run_layout->addWidget(start_batch_tasks_button_);
    page_layout->addLayout(run_layout);

    connect(add_batch_task_button_, &QPushButton::clicked, this,
            &RemoteSamplingValidator::HandleAddBatchTasks);
    connect(remove_batch_task_button_, &QPushButton::clicked, this,
            &RemoteSamplingValidator::HandleRemoveBatchTask);
    connect(clear_queued_batch_tasks_button_, &QPushButton::clicked, this,
            &RemoteSamplingValidator::HandleClearQueuedBatchTasks);
    connect(start_batch_tasks_button_, &QPushButton::clicked, this,
            &RemoteSamplingValidator::HandleStartBatchTasks);
    connect(cancel_batch_tasks_button_, &QPushButton::clicked, this,
            &RemoteSamplingValidator::HandleCancelBatchTasks);
    connect(retry_failed_batch_tasks_button_, &QPushButton::clicked, this,
            &RemoteSamplingValidator::HandleRetryFailedBatchTasks);
    connect(show_batch_error_button_, &QPushButton::clicked, this,
            &RemoteSamplingValidator::HandleShowBatchError);
    connect(browse_batch_study_area_button_, &QPushButton::clicked, this,
            &RemoteSamplingValidator::HandleBrowseBatchStudyArea);
    connect(browse_batch_output_directory_button_, &QPushButton::clicked, this,
            &RemoteSamplingValidator::HandleBrowseBatchOutputDirectory);
    connect(batch_operation_combo_box_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &RemoteSamplingValidator::UpdateBatchOperationControls);
    connect(batch_dataset_type_combo_box_,
            qOverload<int>(&QComboBox::currentIndexChanged), this,
            &RemoteSamplingValidator::UpdateBatchOperationControls);
    connect(batch_clip_mode_combo_box_,
            qOverload<int>(&QComboBox::currentIndexChanged), this,
            &RemoteSamplingValidator::UpdateBatchOperationControls);
    connect(batch_source_crs_combo_box_, &QComboBox::currentTextChanged,
            this, [this]() { CaptureBatchDefaults(); });
    connect(batch_target_crs_combo_box_, &QComboBox::currentTextChanged,
            this, [this]() { CaptureBatchDefaults(); });
    connect(batch_study_area_line_edit_, &QLineEdit::textChanged,
            this, [this]() { CaptureBatchDefaults(); });
    connect(batch_output_directory_line_edit_, &QLineEdit::textChanged,
            this, [this]() { CaptureBatchDefaults(); });
    connect(batch_concurrency_spin_box_, qOverload<int>(&QSpinBox::valueChanged),
            this, [this]() { CaptureBatchDefaults(); });
    connect(batch_resampling_combo_box_,
            qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this]() { CaptureBatchDefaults(); });
    connect(batch_task_table_widget_, &QTableWidget::itemSelectionChanged,
            this, &RemoteSamplingValidator::UpdateBatchButtons);

    batch_job_runner_ = std::make_unique<sampling::BatchJobRunner>();
    connect(batch_job_runner_.get(), &sampling::BatchJobRunner::JobProgress,
            this, [this](const sampling::BatchProgress& progress) {
                const int row = FindBatchTaskRow(progress.job_id);
                if (row >= 0) {
                    const auto previous = BatchTaskStatusAt(row);
                    SetBatchTaskStatus(row, sampling::BatchJobStatus::kRunning,
                                       progress.percent, QString());
                    if (previous != sampling::BatchJobStatus::kRunning) UpdateBatchButtons();
                }
            }, Qt::QueuedConnection);
    connect(batch_job_runner_.get(), &sampling::BatchJobRunner::JobFinished,
            this, [this](const sampling::BatchJobResult& result) {
                const int row = FindBatchTaskRow(result.job_id);
                if (row < 0) {
                    return;
                }
                if (result.status == sampling::BatchJobStatus::kCompleted) {
                    ++batch_completed_;
                    batch_snapshots_.remove(result.job_id);
                } else if (result.status == sampling::BatchJobStatus::kCancelled) {
                    ++batch_cancelled_;
                } else {
                    ++batch_failed_;
                }
                const QString error = result.error_message.isEmpty()
                    ? result.warnings.join(QStringLiteral("\n"))
                    : result.error_message;
                if (result.status == sampling::BatchJobStatus::kCompleted && !error.isEmpty()) {
                    AppendLog(tr("[批处理][任务 %1][提示] %2").arg(result.job_id).arg(error));
                }
                ApplyBatchTaskResult(
                    row, result.status, result.output_path,
                    static_cast<int>(qMin<qint64>(result.processed_count,
                                                  std::numeric_limits<int>::max())),
                    QDateTime::currentDateTime().toString(Qt::ISODate), error);

                if (result.status == sampling::BatchJobStatus::kCompleted) {
                    const QTableWidgetItem* settings =
                        batch_task_table_widget_->item(
                            row, kBatchTaskTypeColumn);
                    const auto dataset_type =
                        static_cast<sampling::BatchDatasetType>(
                            settings->data(kBatchDatasetTypeRole).toInt());
                    const auto operation =
                        static_cast<sampling::BatchOperation>(
                            settings->data(kBatchOperationRole).toInt());

                    if (dataset_type == sampling::BatchDatasetType::kRaster) {
                        if (operation == sampling::BatchOperation::kProcess &&
                            !result.output_path.isEmpty()) {
                            MountBatchRasterOutput(result.output_path);
                        } else if (
                            operation == sampling::BatchOperation::kImport &&
                            !result.input_path.isEmpty()) {
                            MountBatchRasterOutput(result.input_path);
                        }
                    }
                }
            }, Qt::QueuedConnection);
    connect(batch_job_runner_.get(), &sampling::BatchJobRunner::AllFinished,
            this, [this]() {
                is_batch_running_ = false;
                CaptureBatchDefaults();
                UpdateBatchButtons();
                RefreshSamplingDesign();
                const int total = batch_completed_ + batch_failed_ + batch_cancelled_;
                const auto title = batch_failed_ == total ? tr("批处理全部失败")
                    : batch_cancelled_ == total ? tr("批处理已全部取消")
                    : batch_failed_ ? tr("批处理部分失败")
                    : batch_cancelled_ ? tr("批处理部分取消") : tr("批处理完成");
                statusBar()->showMessage(tr("%1，共 %2 项，成功 %3，失败 %4，取消 %5")
                    .arg(title).arg(total).arg(batch_completed_).arg(batch_failed_).arg(batch_cancelled_), 8000);
                if (close_after_batch_) {
                    close_after_batch_ = false;
                    QTimer::singleShot(0, this, &QWidget::close);
                }
            }, Qt::QueuedConnection);

    task_tab_widget_->addTab(scroll_area, tr("批处理"));
    RestoreBatchDefaults();
    UpdateBatchButtons();
}

void RemoteSamplingValidator::HandleBrowseBatchStudyArea() {
    const auto mode = static_cast<sampling::BatchClipMode>(
        batch_clip_mode_combo_box_->currentData().toInt());
    QString path;
    if (mode == sampling::BatchClipMode::kMatchedStudyArea) {
        path = QFileDialog::getExistingDirectory(this, tr("选择研究区目录"),
                                                 batch_study_area_line_edit_->text());
    } else {
        path = QFileDialog::getOpenFileName(
            this, tr("选择研究区数据"), batch_study_area_line_edit_->text(),
            tr("矢量数据 (*.shp *.gpkg *.geojson *.json);;所有文件 (*.*)"));
    }
    if (!path.isEmpty()) {
        batch_study_area_line_edit_->setText(QFileInfo(path).absoluteFilePath());
        CaptureBatchDefaults();
    }
}

void RemoteSamplingValidator::HandleBrowseBatchOutputDirectory() {
    const QString path = QFileDialog::getExistingDirectory(
        this, tr("选择输出目录"), batch_output_directory_line_edit_->text());
    if (!path.isEmpty()) {
        batch_output_directory_line_edit_->setText(QDir(path).absolutePath());
        CaptureBatchDefaults();
    }
}

void RemoteSamplingValidator::UpdateBatchOperationControls() {
    if (batch_operation_combo_box_ == nullptr) {
        return;
    }
    const auto operation = static_cast<sampling::BatchOperation>(
        batch_operation_combo_box_->currentData().toInt());
    if (operation == sampling::BatchOperation::kSample) {
        const int index = batch_dataset_type_combo_box_->findData(
            static_cast<int>(sampling::BatchDatasetType::kRaster));
        batch_dataset_type_combo_box_->setCurrentIndex(index);
    } else if (operation == sampling::BatchOperation::kAccuracyReport) {
        const int index = batch_dataset_type_combo_box_->findData(
            static_cast<int>(sampling::BatchDatasetType::kCsv));
        batch_dataset_type_combo_box_->setCurrentIndex(index);
    }
    const auto type = static_cast<sampling::BatchDatasetType>(
        batch_dataset_type_combo_box_->currentData().toInt());
    const bool sample = operation == sampling::BatchOperation::kSample;
    const bool report = operation == sampling::BatchOperation::kAccuracyReport;
    batch_dataset_type_combo_box_->setEnabled(!sample && !report);
    batch_source_crs_combo_box_->setEnabled(type == sampling::BatchDatasetType::kCsv && !report);
    const bool requires_area = operation == sampling::BatchOperation::kClip || sample;
    batch_clip_mode_combo_box_->setEnabled(requires_area || operation == sampling::BatchOperation::kProcess);
    if (requires_area && batch_clip_mode_combo_box_->currentData().toInt()
            == static_cast<int>(sampling::BatchClipMode::kNone)) {
        batch_clip_mode_combo_box_->setCurrentIndex(1);
    }
    const bool needs_target = operation == sampling::BatchOperation::kReproject
                              || operation == sampling::BatchOperation::kProcess;
    const bool needs_output = operation != sampling::BatchOperation::kImport;
    batch_target_crs_combo_box_->setEnabled(needs_target && !is_batch_running_);
    const bool raster = type == sampling::BatchDatasetType::kRaster && needs_target;
    batch_raster_content_combo_box_->setEnabled(raster);
    const bool continuous = batch_raster_content_combo_box_->currentData().toInt()
        == static_cast<int>(sampling::RasterContentType::kContinuous);
    // Keep the saved continuous preference separate from the effective
    // nearest-neighbour setting shown for classification and clip-only jobs.
    const QSignalBlocker block_resampling(batch_resampling_combo_box_);
    const int resampling = raster && continuous ? task_state_.batch_defaults.resampling
        : static_cast<int>(sampling::RasterResampling::kNearest);
    batch_resampling_combo_box_->setCurrentIndex(batch_resampling_combo_box_->findData(resampling));
    batch_resampling_combo_box_->setEnabled(raster && continuous && !is_batch_running_);
    const bool needs_study_area = requires_area || (operation == sampling::BatchOperation::kProcess
        && batch_clip_mode_combo_box_->currentData().toInt() != static_cast<int>(sampling::BatchClipMode::kNone));
    batch_study_area_line_edit_->setEnabled(needs_study_area && !is_batch_running_);
    browse_batch_study_area_button_->setEnabled(needs_study_area && !is_batch_running_);
    batch_output_directory_line_edit_->setEnabled(
        needs_output && !is_batch_running_);
    browse_batch_output_directory_button_->setEnabled(
        needs_output && !is_batch_running_);
    CaptureBatchDefaults();
}

void RemoteSamplingValidator::HandleAddBatchTasks() {
    if (is_batch_running_) {
        return;
    }
    const auto type = static_cast<sampling::BatchDatasetType>(
        batch_dataset_type_combo_box_->currentData().toInt());
    const auto operation = static_cast<sampling::BatchOperation>(
        batch_operation_combo_box_->currentData().toInt());
    QString filter;
    if (type == sampling::BatchDatasetType::kRaster) {
        filter = tr("栅格数据 (*.tif *.tiff *.jp2 *.h5 *.hdf5 *.img *.dat *.ntf *.nitf *.bmp *.gif *.png *.jpg *.jpeg);;所有文件 (*.*)");
    } else if (type == sampling::BatchDatasetType::kVector) {
        filter = tr("矢量数据 (*.shp *.gpkg *.geojson *.json);;所有文件 (*.*)");
    } else {
        filter = tr("CSV 文件 (*.csv);;所有文件 (*.*)");
    }
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, tr("添加批处理输入"), QString(), filter);
    if (paths.isEmpty()) {
        return;
    }
    if (operation != sampling::BatchOperation::kImport &&
        batch_output_directory_line_edit_->text().trimmed().isEmpty()) {
        HandleBrowseBatchOutputDirectory();
    }
    const QString output_directory =
        batch_output_directory_line_edit_->text().trimmed();
    if (operation != sampling::BatchOperation::kImport &&
        output_directory.isEmpty()) {
        return;
    }
    for (const QString& path : paths) {
        AddBatchTaskRow(QFileInfo(path).absoluteFilePath(), output_directory);
    }
    CaptureBatchDefaults();
    UpdateBatchButtons();
}

void RemoteSamplingValidator::AddBatchTaskRow(
    const QString& input_path, const QString& output_directory) {
    const int id = next_batch_task_id_++;
    const auto operation = static_cast<sampling::BatchOperation>(
        batch_operation_combo_box_->currentData().toInt());
    const auto type = static_cast<sampling::BatchDatasetType>(
        batch_dataset_type_combo_box_->currentData().toInt());
    QString output_path;
    if (operation != sampling::BatchOperation::kImport) {
        if (operation == sampling::BatchOperation::kSample
            || operation == sampling::BatchOperation::kAccuracyReport) {
            output_path = QDir(output_directory).filePath(
                QStringLiteral("job_%1").arg(id, 6, 10, QLatin1Char('0')));
        } else {
            output_path = QDir(output_directory).filePath(
                QStringLiteral("%1_%2.%3")
                    .arg(QFileInfo(input_path).completeBaseName())
                    .arg(OperationText(operation).toLower())
                    .arg(OutputExtension(type)));
        }
    }
    const int row = batch_task_table_widget_->rowCount();
    batch_task_table_widget_->insertRow(row);
    auto* id_item = new QTableWidgetItem(QString::number(id));
    id_item->setTextAlignment(Qt::AlignCenter);
    batch_task_table_widget_->setItem(row, kBatchTaskIdColumn, id_item);
    auto* operation_item = new QTableWidgetItem(OperationText(operation));
    operation_item->setData(kBatchOperationRole, static_cast<int>(operation));
    operation_item->setData(kBatchDatasetTypeRole, static_cast<int>(type));
    operation_item->setData(kBatchSourceCrsRole,
                            EffectiveCrs(batch_source_crs_combo_box_));
    operation_item->setData(kBatchTargetCrsRole,
                            EffectiveCrs(batch_target_crs_combo_box_));
    operation_item->setData(kBatchClipModeRole,
                            batch_clip_mode_combo_box_->currentData());
    operation_item->setData(kBatchStudyAreaRole,
                            batch_study_area_line_edit_->text().trimmed());
    operation_item->setData(kBatchRasterContentRole, batch_raster_content_combo_box_->currentData());
    operation_item->setData(kBatchResamplingRole,
                            batch_resampling_combo_box_->currentData());
    batch_task_table_widget_->setItem(row, kBatchTaskTypeColumn, operation_item);
    auto* input_item = new QTableWidgetItem(input_path);
    input_item->setToolTip(input_path);
    batch_task_table_widget_->setItem(row, kBatchTaskInputColumn, input_item);
    auto* output_item = new QTableWidgetItem(output_path);
    output_item->setToolTip(output_path);
    batch_task_table_widget_->setItem(row, kBatchTaskOutputColumn, output_item);
    for (int column : {kBatchTaskStatusColumn, kBatchTaskProgressColumn,
                       kBatchTaskSampleCountColumn,
                       kBatchTaskCompletionTimeColumn, kBatchTaskErrorColumn}) {
        batch_task_table_widget_->setItem(row, column, new QTableWidgetItem());
    }
    SetBatchTaskStatus(row, sampling::BatchJobStatus::kQueued, 0, QString());
}

int RemoteSamplingValidator::FindBatchTaskRow(int task_id) const {
    if (batch_task_table_widget_ == nullptr) {
        return -1;
    }
    for (int row = 0; row < batch_task_table_widget_->rowCount(); ++row) {
        const QTableWidgetItem* item =
            batch_task_table_widget_->item(row, kBatchTaskIdColumn);
        if (item != nullptr && item->text().toInt() == task_id) {
            return row;
        }
    }
    return -1;
}

sampling::BatchJobStatus RemoteSamplingValidator::BatchTaskStatusAt(int row) const {
    if (batch_task_table_widget_ == nullptr || row < 0
        || row >= batch_task_table_widget_->rowCount()) {
        return sampling::BatchJobStatus::kFailed;
    }
    const QTableWidgetItem* item =
        batch_task_table_widget_->item(row, kBatchTaskStatusColumn);
    return item == nullptr
        ? sampling::BatchJobStatus::kFailed
        : static_cast<sampling::BatchJobStatus>(
              item->data(kBatchTaskStatusRole).toInt());
}

QString RemoteSamplingValidator::BatchTaskStatusText(
    sampling::BatchJobStatus status) const {
    switch (status) {
    case sampling::BatchJobStatus::kQueued: return tr("等待中");
    case sampling::BatchJobStatus::kRunning: return tr("运行中");
    case sampling::BatchJobStatus::kCompleted: return tr("已完成");
    case sampling::BatchJobStatus::kFailed: return tr("失败");
    case sampling::BatchJobStatus::kCancelled: return tr("已取消");
    }
    return tr("未知");
}

void RemoteSamplingValidator::SetBatchTaskStatus(
    int row, sampling::BatchJobStatus status, int progress,
    const QString& error_message) {
    if (row < 0 || row >= batch_task_table_widget_->rowCount()) {
        return;
    }
    QTableWidgetItem* status_item =
        batch_task_table_widget_->item(row, kBatchTaskStatusColumn);
    QTableWidgetItem* progress_item =
        batch_task_table_widget_->item(row, kBatchTaskProgressColumn);
    QTableWidgetItem* error_item =
        batch_task_table_widget_->item(row, kBatchTaskErrorColumn);
    status_item->setData(kBatchTaskStatusRole, static_cast<int>(status));
    status_item->setText(BatchTaskStatusText(status));
    status_item->setIcon(StatusIcon(this, status));
    const int bounded = status == sampling::BatchJobStatus::kQueued
        ? 0 : qBound(0, progress, 100);
    progress_item->setData(kBatchTaskProgressRole, bounded);
    progress_item->setText(QStringLiteral("%1%").arg(bounded));
    error_item->setText(error_message);
    error_item->setToolTip(error_message);
}

void RemoteSamplingValidator::ApplyBatchTaskResult(
    int row, sampling::BatchJobStatus status, const QString& output_path,
    int sample_count, const QString& completion_time,
    const QString& error_message) {
    QTableWidgetItem* output =
        batch_task_table_widget_->item(row, kBatchTaskOutputColumn);
    output->setText(output_path);
    output->setToolTip(output_path);
    batch_task_table_widget_->item(row, kBatchTaskSampleCountColumn)
        ->setText(QString::number(qMax(0, sample_count)));
    batch_task_table_widget_->item(row, kBatchTaskCompletionTimeColumn)
        ->setText(completion_time);
    SetBatchTaskStatus(row, status, 100, error_message);
    UpdateBatchButtons();
}

void RemoteSamplingValidator::MountBatchRasterOutput(
    const QString& file_path) {
    sampling::RasterReader reader;
    const sampling::OperationResult result = reader.Open(file_path);

    if (!result.ok) {
        AppendLog(
            tr("[图层][错误] 批处理栅格结果无法显示：%1")
            .arg(result.message));
        return;
    }

    MountOverlayClassificationLayer(
        file_path,
        reader.display_data());
}

void RemoteSamplingValidator::HandleRemoveBatchTask() {
    const int row = batch_task_table_widget_->currentRow();
    if (row < 0 || is_batch_running_) {
        return;
    }
    const auto status = BatchTaskStatusAt(row);
    if (status == sampling::BatchJobStatus::kQueued
        || status == sampling::BatchJobStatus::kFailed
        || status == sampling::BatchJobStatus::kCancelled) {
        batch_snapshots_.remove(batch_task_table_widget_->item(row, kBatchTaskIdColumn)->text().toInt());
        batch_task_table_widget_->removeRow(row);
        UpdateBatchButtons();
    }
}

void RemoteSamplingValidator::HandleClearQueuedBatchTasks() {
    if (is_batch_running_) {
        return;
    }
    for (int row = batch_task_table_widget_->rowCount() - 1; row >= 0; --row) {
        if (BatchTaskStatusAt(row) == sampling::BatchJobStatus::kQueued) {
            batch_task_table_widget_->removeRow(row);
        }
    }
    UpdateBatchButtons();
}

bool RemoteSamplingValidator::BuildBatchRequests(
    QVector<sampling::BatchJobRequest>* requests,
    QString* error_message) const {
    if (requests == nullptr) {
        return false;
    }
    requests->clear();
    // Index each matched-study-area directory once. Case-folded base names make
    // matching deterministic on Windows, and duplicates are rejected before
    // any worker can create output.
    QHash<QString, QHash<QString, QStringList>> matched_areas_by_directory;
    for (int row = 0; row < batch_task_table_widget_->rowCount(); ++row) {
        if (BatchTaskStatusAt(row) != sampling::BatchJobStatus::kQueued) {
            continue;
        }
        sampling::BatchJobRequest request;
        const QTableWidgetItem* settings =
            batch_task_table_widget_->item(row, kBatchTaskTypeColumn);
        request.id = batch_task_table_widget_->item(row, kBatchTaskIdColumn)
                         ->text().toInt();
        request.operation = static_cast<sampling::BatchOperation>(
            settings->data(kBatchOperationRole).toInt());
        request.dataset_type = static_cast<sampling::BatchDatasetType>(
            settings->data(kBatchDatasetTypeRole).toInt());
        request.input_path =
            batch_task_table_widget_->item(row, kBatchTaskInputColumn)->text();
        request.output_path =
            batch_task_table_widget_->item(row, kBatchTaskOutputColumn)->text();
        request.source_crs = settings->data(kBatchSourceCrsRole).toString();
        request.target_crs = settings->data(kBatchTargetCrsRole).toString();
        request.clip_mode = static_cast<sampling::BatchClipMode>(
            settings->data(kBatchClipModeRole).toInt());
        request.resampling = static_cast<sampling::RasterResampling>(
            settings->data(kBatchResamplingRole).toInt());
        request.raster_content = static_cast<sampling::RasterContentType>(
            settings->data(kBatchRasterContentRole).toInt());
        request.study_area_path = settings->data(kBatchStudyAreaRole).toString();
        request = sampling::EffectiveBatchRequest(request);
        if (request.clip_mode == sampling::BatchClipMode::kMatchedStudyArea) {
            const QString directory_key =
                QDir(request.study_area_path).absolutePath().toCaseFolded();
            if (!matched_areas_by_directory.contains(directory_key)) {
                QHash<QString, QStringList> index;
                const QFileInfoList files = QDir(request.study_area_path).entryInfoList(
                    {QStringLiteral("*.shp"), QStringLiteral("*.gpkg"),
                     QStringLiteral("*.geojson"), QStringLiteral("*.json")},
                    QDir::Files | QDir::Readable, QDir::Name);
                for (const QFileInfo& file : files) {
                    const QString key =
                        file.completeBaseName().trimmed().toCaseFolded();
                    if (!key.isEmpty()) {
                        index[key].push_back(file.absoluteFilePath());
                    }
                }
                for (auto it = index.cbegin(); it != index.cend(); ++it) {
                    if (it.value().size() != 1) {
                        if (error_message != nullptr) {
                            *error_message =
                                tr("研究区匹配键重复：%1")
                                    .arg(it.key());
                        }
                        return false;
                    }
                }
                matched_areas_by_directory.insert(directory_key, index);
            }
            const QString key = QFileInfo(request.input_path)
                                    .completeBaseName().trimmed().toCaseFolded();
            const QStringList matches =
                matched_areas_by_directory.value(directory_key).value(key);
            if (matches.size() != 1) {
                if (error_message != nullptr) {
                    *error_message = tr("输入 %1 必须且只能匹配一个研究区")
                                         .arg(QFileInfo(request.input_path).fileName());
                }
                return false;
            }
            request.study_area_path = matches.front();
        }
        requests->push_back(request);
    }
    return true;
}

bool RemoteSamplingValidator::ConfirmBatchOutputs(
    QVector<sampling::BatchJobRequest>* requests) {
    // Include inputs outside this submission, e.g. a waiting row during retry.
    QStringList protected_inputs;
    for (int row = 0; row < batch_task_table_widget_->rowCount(); ++row) {
        const auto* settings = batch_task_table_widget_->item(row, kBatchTaskTypeColumn);
        const auto input = batch_task_table_widget_->item(row, kBatchTaskInputColumn)->text();
        protected_inputs.append(input);
        sampling::BatchJobRequest queued;
        queued.operation = static_cast<sampling::BatchOperation>(settings->data(kBatchOperationRole).toInt());
        queued.clip_mode = static_cast<sampling::BatchClipMode>(settings->data(kBatchClipModeRole).toInt());
        queued.study_area_path = settings->data(kBatchStudyAreaRole).toString();
        queued = sampling::EffectiveBatchRequest(queued);
        if (queued.clip_mode == sampling::BatchClipMode::kMatchedStudyArea) {
            const QDir dir(queued.study_area_path);
            const auto base = QFileInfo(input).completeBaseName();
            for (const auto* ext : {".shp", ".gpkg", ".geojson", ".json"}) {
                protected_inputs.append(dir.filePath(base + ext));
            }
        } else if (!queued.study_area_path.isEmpty()) {
            protected_inputs.append(queued.study_area_path);
        }
    }

    QStringList existing;
    const auto validation = sampling::DatasetInspector::ValidateBatchPaths(
        *requests, &existing, protected_inputs);
    if (!validation.ok) {
        QMessageBox::warning(this, tr("批处理预检失败"), validation.message);
        return false;
    }
    if (!existing.isEmpty()) {
        QStringList files;
        for (const auto& file : existing) files.append(QDir::toNativeSeparators(file));
        QMessageBox prompt(QMessageBox::Warning, tr("确认覆盖已有成果"),
            tr("以下 %1 个文件已存在，继续将覆盖原文件。可取消并更换输出目录。\n%2")
                .arg(files.size()).arg(files.mid(0, 4).join('\n')),
            QMessageBox::Yes | QMessageBox::Cancel, this);
        prompt.setTextFormat(Qt::PlainText);
        if (files.size() > 4) prompt.setDetailedText(files.join('\n'));
        prompt.button(QMessageBox::Yes)->setText(tr("确认覆盖"));
        prompt.button(QMessageBox::Cancel)->setText(tr("取消"));
        prompt.setDefaultButton(QMessageBox::Cancel);
        if (prompt.exec() != QMessageBox::Yes) return false;
    }
    for (auto& request : *requests) request.approved_outputs = existing;
    return true;
}

void RemoteSamplingValidator::HandleStartBatchTasks() {
    if (is_sampling_busy_ || is_batch_running_ || batch_job_runner_ == nullptr) {
        return;
    }
    QVector<sampling::BatchJobRequest> requests;
    QString error;
    if (!BuildBatchRequests(&requests, &error)) {
        QMessageBox::warning(this, tr("批处理预检失败"), error);
        return;
    }
    if (requests.isEmpty()) {
        return;
    }
    bool has_sampling = false;
    for (const auto& request : requests) {
        has_sampling = has_sampling
            || request.operation == sampling::BatchOperation::kSample;
    }
    if (has_sampling) {
        sampling::SamplingParameters parameters;
        QStringList errors;
        QHash<QWidget*, QStringList> field_errors;
        if (!ValidateSamplingParameters(&parameters, &errors, false, false,
                                        &field_errors)) {
            QMessageBox::warning(this, tr("抽样参数无效"),
                                 errors.join(QStringLiteral("\n")));
            return;
        }
        const auto method = static_cast<sampling::SamplingMethod>(
            sampling_method_combo_box_->currentData().toInt());
        for (auto& request : requests) {
            request.sampling_method = method;
            request.sampling_parameters = parameters;
        }
    }
    if (!ConfirmBatchOutputs(&requests)) return;
    CaptureBatchDefaults();
    SubmitBatchRequests(requests, batch_concurrency_spin_box_->value());
}

void RemoteSamplingValidator::SubmitBatchRequests(
    const QVector<sampling::BatchJobRequest>& requests, int concurrency) {
    if (requests.isEmpty() || is_sampling_busy_ || is_batch_running_) return;
    for (const auto& request : requests) {
        auto snapshot = request;
        snapshot.approved_outputs.clear();
        batch_snapshots_.insert(request.id, snapshot);
        const int row = FindBatchTaskRow(request.id);
        SetBatchTaskStatus(row, sampling::BatchJobStatus::kQueued, 0, QString());
        batch_task_table_widget_->item(row, kBatchTaskCompletionTimeColumn)->setText(QString());
        batch_task_table_widget_->item(row, kBatchTaskSampleCountColumn)->setText(QString());
        auto* output = batch_task_table_widget_->item(row, kBatchTaskOutputColumn);
        output->setText(request.output_path);
        output->setToolTip(request.output_path);
    }
    batch_completed_ = batch_failed_ = batch_cancelled_ = 0;
    batch_cancel_requested_ = false;
    batch_job_runner_->SetMaximumConcurrency(concurrency);
    is_batch_running_ = true;
    UpdateBatchButtons();
    RefreshSamplingDesign();
    batch_job_runner_->Submit(requests);
}

void RemoteSamplingValidator::HandleCancelBatchTasks() {
    if (batch_job_runner_ != nullptr && is_batch_running_) {
        batch_cancel_requested_ = true;
        batch_job_runner_->CancelAll();
        cancel_batch_tasks_button_->setEnabled(false);
        statusBar()->showMessage(tr("正在取消批处理任务……"));
    }
}

void RemoteSamplingValidator::HandleRetryFailedBatchTasks() {
    if (is_sampling_busy_ || is_batch_running_ || !batch_job_runner_) return;
    QVector<sampling::BatchJobRequest> retry;
    for (int row = 0; row < batch_task_table_widget_->rowCount(); ++row) {
        const auto status = BatchTaskStatusAt(row);
        if (status != sampling::BatchJobStatus::kFailed &&
            status != sampling::BatchJobStatus::kCancelled) continue;
        const int id = batch_task_table_widget_->item(row, kBatchTaskIdColumn)->text().toInt();
        const auto snapshot = batch_snapshots_.constFind(id);
        if (snapshot == batch_snapshots_.cend()) {
            QMessageBox::warning(this, tr("无法重试"), tr("任务 %1 缺少原始参数，请重新添加。").arg(id));
            return;
        }
        const auto validation = sampling::DatasetInspector::ValidateRequest(*snapshot, nullptr);
        if (!validation.ok) {
            QMessageBox::warning(this, tr("批处理重试预检失败"), tr("任务 %1：%2").arg(id).arg(validation.message));
            return;
        }
        retry.append(*snapshot);
    }
    if (!ConfirmBatchOutputs(&retry)) return;
    SubmitBatchRequests(retry, batch_concurrency_spin_box_->value());
}

void RemoteSamplingValidator::HandleShowBatchError() {
    const int row = batch_task_table_widget_->currentRow();
    if (row < 0) {
        return;
    }
    const QString error =
        batch_task_table_widget_->item(row, kBatchTaskErrorColumn)->text();
    if (!error.isEmpty()) {
        QMessageBox::information(this, tr("批处理任务详情"), error);
    }
}

void RemoteSamplingValidator::UpdateBatchButtons() {
    if (batch_task_table_widget_ == nullptr) {
        return;
    }
    int queued = 0;
    int running = 0;
    int completed = 0;
    int failed = 0;
    int cancelled = 0;
    for (int row = 0; row < batch_task_table_widget_->rowCount(); ++row) {
        switch (BatchTaskStatusAt(row)) {
        case sampling::BatchJobStatus::kQueued: ++queued; break;
        case sampling::BatchJobStatus::kRunning: ++running; break;
        case sampling::BatchJobStatus::kCompleted: ++completed; break;
        case sampling::BatchJobStatus::kFailed: ++failed; break;
        case sampling::BatchJobStatus::kCancelled: ++cancelled; break;
        }
    }
    const int selected = batch_task_table_widget_->currentRow();
    bool removable = false;
    bool has_error = false;
    if (selected >= 0) {
        const auto status = BatchTaskStatusAt(selected);
        removable = status == sampling::BatchJobStatus::kQueued
            || status == sampling::BatchJobStatus::kFailed
            || status == sampling::BatchJobStatus::kCancelled;
        has_error = !batch_task_table_widget_->item(
            selected, kBatchTaskErrorColumn)->text().isEmpty();
    }
    batch_configuration_widget_->setEnabled(!is_batch_running_);
    add_batch_task_button_->setEnabled(!is_batch_running_);
    remove_batch_task_button_->setEnabled(!is_batch_running_ && removable);
    clear_queued_batch_tasks_button_->setEnabled(!is_batch_running_ && queued > 0);
    const bool idle = !is_sampling_busy_ && !is_batch_running_;
    start_batch_tasks_button_->setEnabled(idle && queued > 0);
    cancel_batch_tasks_button_->setEnabled(is_batch_running_ && !batch_cancel_requested_);
    retry_failed_batch_tasks_button_->setEnabled(
        idle && (failed > 0 || cancelled > 0));
    show_batch_error_button_->setEnabled(has_error);
    batch_summary_label_->setText(
        tr("共 %1 | 等待 %2 | 运行 %3 | 完成 %4 | 失败 %5 | 取消 %6")
            .arg(batch_task_table_widget_->rowCount()).arg(queued).arg(running)
            .arg(completed).arg(failed).arg(cancelled));
    batch_availability_label_->setVisible(is_batch_running_);
    batch_availability_label_->setText(
        is_batch_running_ ? tr("任务运行期间配置已锁定。") : QString());
    if (new_task_action_) new_task_action_->setEnabled(idle && !Seed47Busy());
    if (open_task_action_) open_task_action_->setEnabled(idle && !Seed47Busy());
    for (auto* action : {add_classification_map_action_,
                         add_study_area_action_, import_sample_points_action_,
                         convert_vector_file_action_, convert_raster_file_action_}) {
        if (action) action->setEnabled(idle);
    }
}

void RemoteSamplingValidator::CaptureBatchDefaults() {
    if (batch_operation_combo_box_ == nullptr || is_restoring_state_) {
        return;
    }
    const BatchDefaultsState previous = task_state_.batch_defaults;
    task_state_.batch_defaults.operation =
        batch_operation_combo_box_->currentData().toInt();
    task_state_.batch_defaults.dataset_type =
        batch_dataset_type_combo_box_->currentData().toInt();
    task_state_.batch_defaults.source_crs = batch_source_crs_combo_box_->currentText();
    task_state_.batch_defaults.target_crs = batch_target_crs_combo_box_->currentText();
    task_state_.batch_defaults.clip_mode =
        batch_clip_mode_combo_box_->currentData().toInt();
    task_state_.batch_defaults.study_area_path =
        batch_study_area_line_edit_->text().trimmed();
    task_state_.batch_defaults.output_directory =
        batch_output_directory_line_edit_->text().trimmed();
    task_state_.batch_defaults.concurrency = batch_concurrency_spin_box_->value();
    if (batch_resampling_combo_box_->isEnabled()) {
        task_state_.batch_defaults.resampling =
            batch_resampling_combo_box_->currentData().toInt();
    }
    const BatchDefaultsState& current = task_state_.batch_defaults;
    const bool changed = previous.operation != current.operation
        || previous.dataset_type != current.dataset_type
        || previous.source_crs != current.source_crs
        || previous.target_crs != current.target_crs
        || previous.clip_mode != current.clip_mode
        || previous.study_area_path != current.study_area_path
        || previous.output_directory != current.output_directory
        || previous.concurrency != current.concurrency
        || previous.resampling != current.resampling;
    if (changed && has_active_task_) {
        SetDirty(true);
    }
}

void RemoteSamplingValidator::RestoreBatchDefaults() {
    if (batch_operation_combo_box_ == nullptr) {
        return;
    }
    const QScopedValueRollback<bool> restoring(is_restoring_state_, true);
    const BatchDefaultsState defaults = task_state_.batch_defaults;
    auto set_data = [](QComboBox* combo, int value) {
        const int index = combo->findData(value);
        if (index >= 0) combo->setCurrentIndex(index);
    };
    set_data(batch_operation_combo_box_, defaults.operation);
    set_data(batch_dataset_type_combo_box_, defaults.dataset_type);
    batch_source_crs_combo_box_->setCurrentText(defaults.source_crs);
    batch_target_crs_combo_box_->setCurrentText(defaults.target_crs);
    set_data(batch_clip_mode_combo_box_, defaults.clip_mode);
    batch_study_area_line_edit_->setText(defaults.study_area_path);
    batch_output_directory_line_edit_->setText(defaults.output_directory);
    batch_concurrency_spin_box_->setValue(qBound(1, defaults.concurrency, 8));
    batch_raster_content_combo_box_->setCurrentIndex(0);
    UpdateBatchOperationControls();
}

void RemoteSamplingValidator::SubmitConversionJob(
    const sampling::BatchJobRequest& source_request) {
    if (is_sampling_busy_ || is_batch_running_ || batch_job_runner_ == nullptr) {
        return;
    }
    QVector<sampling::BatchJobRequest> conversion{source_request};
    auto& request = conversion.first();
    statusBar()->clearMessage();
    if (request.dataset_type == sampling::BatchDatasetType::kVector) {
        const auto resolved = sampling::VectorBatchProcessor::ResolveOutput(&request);
        if (!resolved.ok) {
            QMessageBox::warning(this, tr("矢量转换预检失败"), resolved.message);
            return;
        }
        if (request.output_path != source_request.output_path) {
            const auto answer = QMessageBox::question(this, tr("确认转换格式"),
                tr("所选格式无法完整保留图层或字段。是否改用 GeoPackage？\n%1")
                    .arg(QDir::toNativeSeparators(request.output_path)),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
            if (answer != QMessageBox::Yes) return;
        }
    }
    if (!ConfirmBatchOutputs(&conversion)) return;
    const QString output_directory = QFileInfo(request.output_path).absolutePath();
    AddBatchTaskRow(request.input_path, output_directory);
    const int row = batch_task_table_widget_->rowCount() - 1;
    request.id = batch_task_table_widget_->item(row, kBatchTaskIdColumn)->text().toInt();
    QTableWidgetItem* settings =
        batch_task_table_widget_->item(row, kBatchTaskTypeColumn);
    settings->setText(OperationText(request.operation));
    settings->setData(kBatchOperationRole, static_cast<int>(request.operation));
    settings->setData(kBatchDatasetTypeRole,
                      static_cast<int>(request.dataset_type));
    settings->setData(kBatchSourceCrsRole, request.source_crs);
    settings->setData(kBatchTargetCrsRole, request.target_crs);
    settings->setData(kBatchClipModeRole, static_cast<int>(request.clip_mode));
    settings->setData(kBatchStudyAreaRole, request.study_area_path);
    settings->setData(kBatchRasterContentRole, static_cast<int>(request.raster_content));
    settings->setData(kBatchResamplingRole,
                      static_cast<int>(request.resampling));
    batch_task_table_widget_->item(row, kBatchTaskOutputColumn)
        ->setText(request.output_path);
    SubmitBatchRequests({request}, 1);
}
