#include "src/ui/remote_sampling_validator.h"
#include "src/ui/remote_sampling_validator_internal.h"
#include "src/ui/ui_theme.h"
#include "src/core/batch_sampler.h"
#include "src/core/sample_io.h"

#include <memory>
#include <utility>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QItemSelectionModel>
#include <QtCore/QtGlobal>
#include <QtCore/QEventLoop>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaObject>
#include <QtCore/QThread>
#include <QtCore/QHash>
#include <QtGui/QClipboard>
#include <QtGui/QIcon>
#include <QtGui/QPainter>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QAction>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QStyledItemDelegate>
#include <QtWidgets/QStyle>
#include <QtWidgets/QStyleOption>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QFrame>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QWidget>

using remote_sampling_validator_internal::BatchWorkerTask;
using remote_sampling_validator_internal::FormatLocalDateTime;
using remote_sampling_validator_internal::ValidateGeneratedSamples;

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

	class BatchProgressDelegate final :
		public QStyledItemDelegate {
	public:
		explicit BatchProgressDelegate(
			QObject* parent)
			: QStyledItemDelegate(parent) {}

		void paint(
			QPainter* painter,
			const QStyleOptionViewItem& option,
			const QModelIndex& index) const override {
			QStyleOptionViewItem item_option(option);
			initStyleOption(&item_option, index);

			// 先绘制普通表格单元格背景、选中和焦点状态，
			// 但不重复绘制百分比文字。
			item_option.text.clear();

			QStyle* const style =
				item_option.widget != nullptr
				? item_option.widget->style()
				: QApplication::style();

			style->drawControl(
				QStyle::CE_ItemViewItem,
				&item_option,
				painter,
				item_option.widget);

			const int progress =
				qBound(
					0,
					index.data(
						kBatchTaskProgressRole)
					.toInt(),
					100);

			QStyleOptionProgressBar progress_option;
			progress_option.rect =
				option.rect.adjusted(6, 6, -6, -6);
			progress_option.direction =
				item_option.direction;
			progress_option.palette =
				item_option.palette;
			progress_option.state =
				item_option.state;
			progress_option.minimum = 0;
			progress_option.maximum = 100;
			progress_option.progress = progress;
			progress_option.text =
				QStringLiteral("%1%").arg(progress);
			progress_option.textVisible = true;
			progress_option.textAlignment =
				Qt::AlignCenter;
			progress_option.orientation =
				Qt::Horizontal;

			style->drawControl(
				QStyle::CE_ProgressBar,
				&progress_option,
				painter,
				item_option.widget);
		}
	};

	QIcon BatchTaskStatusIcon(
		const QWidget* widget,
		sampling::BatchTaskStatus status) {
		if (widget == nullptr) {
			return QIcon();
		}

		QStyle::StandardPixmap standard_pixmap =
			QStyle::SP_ArrowRight;

		switch (status) {
		case sampling::BatchTaskStatus::kQueued:
			standard_pixmap =
				QStyle::SP_ArrowRight;
			break;

		case sampling::BatchTaskStatus::kRunning:
			standard_pixmap =
				QStyle::SP_BrowserReload;
			break;

		case sampling::BatchTaskStatus::kCompleted:
			standard_pixmap =
				QStyle::SP_DialogApplyButton;
			break;

		case sampling::BatchTaskStatus::kFailed:
			standard_pixmap =
				QStyle::SP_MessageBoxCritical;
			break;
		}

		return widget->style()->standardIcon(
			standard_pixmap,
			nullptr,
			widget);
	}

}  // namespace

void RemoteSamplingValidator::
CreateBatchProcessingPage() {
	auto* scroll_area =
		new QScrollArea(task_tab_widget_);

	scroll_area->setObjectName(
		"batch_processing_scroll_area");
	scroll_area->setWidgetResizable(true);
	scroll_area->setFrameShape(QFrame::NoFrame);
	scroll_area->setFocusPolicy(Qt::NoFocus);
	scroll_area->setHorizontalScrollBarPolicy(
		Qt::ScrollBarAlwaysOff);
	scroll_area->setVerticalScrollBarPolicy(
		Qt::ScrollBarAsNeeded);

	auto* page = new QWidget(scroll_area);

	page->setObjectName(
		"batch_processing_page");

	scroll_area->setWidget(page);

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(
		12, 12, 12, 12);

	page_layout->setSpacing(8);

	auto* description_title_label =
		new QLabel(
			tr("批处理说明"),
			page);

	UiTheme::SetTextRole(
		description_title_label,
		UiTheme::TextRole::kSectionTitle);

	auto* description_label =
		new QLabel(
			tr("一次可添加多个研究区。"
				"每条任务写入独立子目录，避免输出覆盖；"
				"单条任务失败不会中断后续任务。"),
			page);

	description_label->setWordWrap(true);
	description_label->setAccessibleName(
		tr("批处理说明"));

	UiTheme::SetTextRole(
		description_label,
		UiTheme::TextRole::kSecondary);

	page_layout->addWidget(
		description_title_label);

	page_layout->addWidget(
		description_label);

	auto* queue_title_label =
		new QLabel(
			tr("队列操作"),
			page);

	UiTheme::SetTextRole(
		queue_title_label,
		UiTheme::TextRole::kSectionTitle);

	page_layout->addWidget(
		queue_title_label);

	auto* edit_button_layout =
		new QHBoxLayout();

	add_batch_task_button_ =
		new QPushButton(
			tr("添加任务"),
			page);

	remove_batch_task_button_ =
		new QPushButton(
			tr("移除任务"),
			page);

	clear_queued_batch_tasks_button_ =
		new QPushButton(
			tr("清空未运行任务"),
			page);

	add_batch_task_button_->setObjectName(
		"add_batch_task_button");

	remove_batch_task_button_->setObjectName(
		"remove_batch_task_button");

	clear_queued_batch_tasks_button_->setObjectName(
		"clear_queued_batch_tasks_button");

	UiTheme::SetControlRole(
		add_batch_task_button_,
		UiTheme::ControlRole::kSecondary);

	UiTheme::SetControlRole(
		remove_batch_task_button_,
		UiTheme::ControlRole::kText);

	UiTheme::SetControlRole(
		clear_queued_batch_tasks_button_,
		UiTheme::ControlRole::kDanger);

	edit_button_layout->addWidget(
		add_batch_task_button_);

	edit_button_layout->addWidget(
		remove_batch_task_button_);

	edit_button_layout->addStretch();

	edit_button_layout->addWidget(
		clear_queued_batch_tasks_button_);

	page_layout->addLayout(
		edit_button_layout);

	auto* table_title_label =
		new QLabel(
			tr("任务表"),
			page);

	UiTheme::SetTextRole(
		table_title_label,
		UiTheme::TextRole::kSectionTitle);

	page_layout->addWidget(
		table_title_label);

	batch_task_table_widget_ =
		new QTableWidget(page);

	batch_task_table_widget_->setObjectName(
		"batch_task_table_widget");

	batch_task_table_widget_->setAccessibleName(
		tr("批处理任务表"));

	batch_task_table_widget_->setAccessibleDescription(
		tr("使用上下方向键选择任务。"
			"失败任务可按 Enter 或双击查看完整错误；"
			"按 Tab 离开任务表。"));

	batch_task_table_widget_->setColumnCount(
		kBatchTaskColumnCount);

	batch_task_table_widget_->
		setHorizontalHeaderLabels(
			QStringList()
			<< tr("任务编号")
			<< tr("任务类型")
			<< tr("输入文件")
			<< tr("输出文件")
			<< tr("状态")
			<< tr("进度")
			<< tr("样本数量")
			<< tr("完成时间")
			<< tr("错误信息"));

	batch_task_table_widget_->
		setSelectionBehavior(
			QAbstractItemView::SelectRows);

	batch_task_table_widget_->
		setSelectionMode(
			QAbstractItemView::SingleSelection);

	// 参数和路径不允许直接在表格中修改。
	// 因而运行中的任务也不可能被修改参数。
	batch_task_table_widget_->
		setEditTriggers(
			QAbstractItemView::NoEditTriggers);

	batch_task_table_widget_->
		setAlternatingRowColors(true);

	batch_task_table_widget_->
		setWordWrap(false);

	batch_task_table_widget_->
		setTabKeyNavigation(false);

	batch_task_table_widget_->
		setCornerButtonEnabled(false);

	// 路径过长时保留开头和文件名，
	// 例如 C:\Users\...\roi_a.geojson。
	batch_task_table_widget_->
		setTextElideMode(
			Qt::ElideMiddle);

	batch_task_table_widget_->
		setHorizontalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	batch_task_table_widget_->
		setSortingEnabled(false);

	batch_task_table_widget_->
		verticalHeader()->setVisible(false);

	batch_task_table_widget_->
		verticalHeader()->setDefaultSectionSize(32);

	batch_task_table_widget_->
		setItemDelegateForColumn(
			kBatchTaskProgressColumn,
			new BatchProgressDelegate(
				batch_task_table_widget_));

	auto* batch_header =
		batch_task_table_widget_->
		horizontalHeader();

	// 所有列允许用户手动拖动宽度，
	// 避免多个 Stretch 列互相挤压。
	batch_header->setSectionResizeMode(
		QHeaderView::Interactive);

	batch_header->setMinimumSectionSize(60);
	batch_header->setStretchLastSection(false);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskIdColumn,
		76);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskTypeColumn,
		96);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskInputColumn,
		220);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskOutputColumn,
		220);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskStatusColumn,
		92);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskProgressColumn,
		116);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskSampleCountColumn,
		84);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskCompletionTimeColumn,
		148);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskErrorColumn,
		200);

	// 仅输入路径列吸收剩余空间；其他列仍允许用户拖动。
	batch_header->setSectionResizeMode(
		kBatchTaskInputColumn,
		QHeaderView::Stretch);

	page_layout->addWidget(
		batch_task_table_widget_,
		1);

	auto* summary_title_label =
		new QLabel(
			tr("执行摘要"),
			page);

	UiTheme::SetTextRole(
		summary_title_label,
		UiTheme::TextRole::kSectionTitle);

	page_layout->addWidget(
		summary_title_label);

	batch_summary_label_ =
		new QLabel(page);

	batch_summary_label_->setObjectName(
		"batch_summary_label");

	batch_summary_label_->setWordWrap(true);
	batch_summary_label_->setAccessibleName(
		tr("批处理执行摘要"));

	UiTheme::SetSurfaceRole(
		batch_summary_label_,
		UiTheme::SurfaceRole::kAlternate);

	page_layout->addWidget(
		batch_summary_label_);

	auto* operation_title_label =
		new QLabel(
			tr("执行操作"),
			page);

	UiTheme::SetTextRole(
		operation_title_label,
		UiTheme::TextRole::kSectionTitle);

	page_layout->addWidget(
		operation_title_label);

	batch_availability_label_ =
		new QLabel(page);

	batch_availability_label_->setObjectName(
		"batch_availability_label");

	batch_availability_label_->setWordWrap(true);
	batch_availability_label_->setVisible(false);
	batch_availability_label_->setAccessibleName(
		tr("批处理运行限制说明"));

	UiTheme::SetFeedbackState(
		batch_availability_label_,
		UiTheme::FeedbackState::kWarning);

	page_layout->addWidget(
		batch_availability_label_);

	auto* run_button_layout =
		new QHBoxLayout();
	
	start_batch_tasks_button_ =
		new QPushButton(
			tr("开始批处理"),
			page);

	retry_failed_batch_tasks_button_ =
		new QPushButton(
			tr("重试全部失败任务"),
			page);

	show_batch_error_button_ =
		new QPushButton(
			tr("查看错误"),
			page);

	start_batch_tasks_button_->setObjectName(
		"start_batch_tasks_button");

	retry_failed_batch_tasks_button_->setObjectName(
		"retry_failed_batch_tasks_button");

	show_batch_error_button_->setObjectName(
		"show_batch_error_button");

	UiTheme::SetControlRole(
		start_batch_tasks_button_,
		UiTheme::ControlRole::kPrimary);

	UiTheme::SetControlRole(
		retry_failed_batch_tasks_button_,
		UiTheme::ControlRole::kSecondary);

	UiTheme::SetControlRole(
		show_batch_error_button_,
		UiTheme::ControlRole::kText);

	run_button_layout->addWidget(
		show_batch_error_button_);

	run_button_layout->addWidget(
		retry_failed_batch_tasks_button_);

	run_button_layout->addStretch();

	run_button_layout->addWidget(
		start_batch_tasks_button_);

	page_layout->addLayout(
		run_button_layout);

	connect(
		add_batch_task_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleAddBatchTasks);

	connect(
		remove_batch_task_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleRemoveBatchTask);

	connect(
		clear_queued_batch_tasks_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleClearQueuedBatchTasks);

	connect(
		start_batch_tasks_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleStartBatchTasks);

	connect(
		retry_failed_batch_tasks_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleRetryFailedBatchTasks);

	connect(
		show_batch_error_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleShowBatchError);

	connect(
		batch_task_table_widget_,
		&QTableWidget::itemSelectionChanged,
		this,
		[this]() {
			UpdateBatchButtons();
		});

	connect(
		batch_task_table_widget_,
		&QTableWidget::cellActivated,
		this,
		[this](int row, int column) {
			Q_UNUSED(column);

			if (BatchTaskStatusAt(row) !=
				sampling::BatchTaskStatus::kFailed) {
				return;
			}

			const QTableWidgetItem* error_item =
				batch_task_table_widget_->item(
					row,
					kBatchTaskErrorColumn);

			if (error_item == nullptr ||
				error_item->text().isEmpty()) {
				return;
			}

			batch_task_table_widget_->setCurrentCell(
				row,
				kBatchTaskStatusColumn);

			HandleShowBatchError();
		});

	QWidget::setTabOrder(
		add_batch_task_button_,
		remove_batch_task_button_);

	QWidget::setTabOrder(
		remove_batch_task_button_,
		clear_queued_batch_tasks_button_);

	QWidget::setTabOrder(
		clear_queued_batch_tasks_button_,
		batch_task_table_widget_);

	QWidget::setTabOrder(
		batch_task_table_widget_,
		show_batch_error_button_);

	QWidget::setTabOrder(
		show_batch_error_button_,
		retry_failed_batch_tasks_button_);

	QWidget::setTabOrder(
		retry_failed_batch_tasks_button_,
		start_batch_tasks_button_);

	task_tab_widget_->addTab(
		scroll_area,
		tr("批处理"));

	UpdateBatchButtons();
}

void RemoteSamplingValidator::
HandleAddBatchTasks() {
	if (is_batch_running_) {
		return;
	}

	const QStringList input_paths =
		QFileDialog::getOpenFileNames(
			this,
			tr("选择多个研究区"),
			QString(),
			tr("研究区文件 "
				"(*.shp *.geojson *.json *.gpkg);;"
				"ESRI Shapefile (*.shp);;"
				"GeoJSON (*.geojson *.json);;"
				"GeoPackage (*.gpkg);;"
				"所有文件 (*.*)"));

	// 取消第一个文件对话框时不创建任何任务。
	if (input_paths.isEmpty()) {
		return;
	}

	const QString output_directory =
		QFileDialog::getExistingDirectory(
			this,
			tr("选择批处理输出目录"),
			QString(),
			QFileDialog::ShowDirsOnly |
			QFileDialog::DontResolveSymlinks);

	// 即使已经选择了输入文件，取消输出目录对话框
	// 也不能创建半成品或空任务。
	if (output_directory.isEmpty()) {
		return;
	}

	const QString absolute_output_directory =
		QDir(output_directory).absolutePath();

	batch_task_table_widget_->setUpdatesEnabled(false);

	for (const QString& input_path : input_paths) {
		AddBatchTaskRow(
			QFileInfo(input_path)
			.absoluteFilePath(),
			absolute_output_directory);
	}

	batch_task_table_widget_->setUpdatesEnabled(true);
	batch_task_table_widget_->viewport()->update();

	UpdateBatchButtons();

	statusBar()->showMessage(
		tr("已添加 %1 条批处理任务")
		.arg(input_paths.size()),
		5000);
}

void RemoteSamplingValidator::
AddBatchTaskRow(
	const QString& input_path,
	const QString& output_directory) {
	if (batch_task_table_widget_ == nullptr) {
		return;
	}

	const int task_id =
		next_batch_task_id_++;

	QString base_name =
		QFileInfo(input_path)
		.completeBaseName();

	if (base_name.isEmpty()) {
		base_name =
			QStringLiteral("roi");
	}

	// B 的单任务调用总是生成 001_xxx_samples.csv。
	// 因此用 A 的永久任务编号创建独立目录，避免输出覆盖。
	const QString task_directory_name =
		QStringLiteral("task_%1")
		.arg(
			task_id,
			6,
			10,
			QLatin1Char('0'));

	const QString task_output_directory =
		QDir(output_directory)
		.filePath(task_directory_name);

	const QString output_file_name =
		QStringLiteral("001_%1_samples.csv")
		.arg(base_name);

	const QString output_path =
		QDir(task_output_directory)
		.filePath(output_file_name);

	const int row =
		batch_task_table_widget_->rowCount();

	batch_task_table_widget_->
		insertRow(row);

	auto* id_item =
		new QTableWidgetItem(
			QString::number(task_id));

	id_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskIdColumn,
		id_item);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskTypeColumn,
		new QTableWidgetItem(
			tr("研究区抽样")));

	auto* input_item =
		new QTableWidgetItem(input_path);

	input_item->setToolTip(input_path);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskInputColumn,
		input_item);

	auto* output_item =
		new QTableWidgetItem(output_path);

	output_item->setToolTip(output_path);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskOutputColumn,
		output_item);

	auto* status_item =
		new QTableWidgetItem();

	status_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskStatusColumn,
		status_item);

	auto* progress_item =
		new QTableWidgetItem();

	progress_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskProgressColumn,
		progress_item);

	auto* sample_count_item =
		new QTableWidgetItem();

	sample_count_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskSampleCountColumn,
		sample_count_item);

	auto* completion_time_item =
		new QTableWidgetItem();

	completion_time_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskCompletionTimeColumn,
		completion_time_item);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskErrorColumn,
		new QTableWidgetItem());

	SetBatchTaskStatus(
		row,
		sampling::BatchTaskStatus::kQueued,
		0,
		QString());
}

int RemoteSamplingValidator::
FindBatchTaskRow(
	int task_id) const {
	if (batch_task_table_widget_ == nullptr) {
		return -1;
	}

	for (int row = 0;
		row < batch_task_table_widget_->rowCount();
		++row) {
		const QTableWidgetItem* id_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskIdColumn);

		if (id_item != nullptr &&
			id_item->text().toInt() == task_id) {
			return row;
		}
	}

	return -1;
}

sampling::BatchTaskStatus
RemoteSamplingValidator::
BatchTaskStatusAt(
	int row) const {
	if (batch_task_table_widget_ == nullptr ||
		row < 0 ||
		row >=
		batch_task_table_widget_->rowCount()) {
		return sampling::BatchTaskStatus::kFailed;
	}

	const QTableWidgetItem* status_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskStatusColumn);

	if (status_item == nullptr) {
		return sampling::BatchTaskStatus::kFailed;
	}

	return static_cast<
		sampling::BatchTaskStatus>(
			status_item->data(
				kBatchTaskStatusRole)
			.toInt());
}

QString RemoteSamplingValidator::
BatchTaskStatusText(
	sampling::BatchTaskStatus status) const {
	switch (status) {
	case sampling::BatchTaskStatus::kQueued:
		return tr("排队");

	case sampling::BatchTaskStatus::kRunning:
		return tr("运行");

	case sampling::BatchTaskStatus::kCompleted:
		return tr("成功");

	case sampling::BatchTaskStatus::kFailed:
		return tr("失败");
	}

	return tr("未知");
}

void RemoteSamplingValidator::
SetBatchTaskStatus(
	int row,
	sampling::BatchTaskStatus status,
	int progress,
	const QString& error_message) {
	if (batch_task_table_widget_ == nullptr ||
		row < 0 ||
		row >= batch_task_table_widget_->rowCount()) {
		return;
	}

	QTableWidgetItem* status_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskStatusColumn);

	QTableWidgetItem* progress_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskProgressColumn);

	QTableWidgetItem* error_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskErrorColumn);

	if (status_item == nullptr ||
		progress_item == nullptr ||
		error_item == nullptr) {
		return;
	}

	const bool status_was_initialized =
		status_item->data(
			kBatchTaskStatusRole)
		.isValid();

	const sampling::BatchTaskStatus current_status =
		BatchTaskStatusAt(row);

	// 迟到的排队事件不能把运行或完成任务改回排队。
	// 失败任务重试时允许 Failed -> Queued。
	if (status ==
		sampling::BatchTaskStatus::kQueued &&
		(current_status ==
			sampling::BatchTaskStatus::kRunning ||
			current_status ==
			sampling::BatchTaskStatus::kCompleted)) {
		return;
	}

	// 终态之后忽略迟到的运行事件。
	if (status ==
		sampling::BatchTaskStatus::kRunning &&
		(current_status ==
			sampling::BatchTaskStatus::kCompleted ||
			current_status ==
			sampling::BatchTaskStatus::kFailed)) {
		return;
	}

	const int bounded_progress =
		qBound(0, progress, 100);

	const bool progress_was_initialized =
		progress_item->data(
			kBatchTaskProgressRole)
		.isValid();

	const int current_progress =
		progress_item->data(
			kBatchTaskProgressRole)
		.toInt();

	const int displayed_progress =
		status == sampling::BatchTaskStatus::kQueued
		? 0
		: qMax(
			current_progress,
			bounded_progress);

	if (!status_was_initialized ||
		current_status != status) {
		status_item->setData(
			kBatchTaskStatusRole,
			static_cast<int>(status));

		status_item->setText(
			BatchTaskStatusText(status));

		status_item->setIcon(
			BatchTaskStatusIcon(
				this,
				status));

		switch (status) {
		case sampling::BatchTaskStatus::kQueued:
			status_item->setToolTip(
				tr("排队｜等待开始批处理"));
			break;

		case sampling::BatchTaskStatus::kRunning:
			status_item->setToolTip(
				tr("运行｜正在执行当前任务"));
			break;

		case sampling::BatchTaskStatus::kCompleted:
			status_item->setToolTip(
				tr("成功｜任务已完成"));
			break;

		case sampling::BatchTaskStatus::kFailed:
			status_item->setToolTip(
				tr("失败｜选择此行后可查看错误或重试"));
			break;
		}
	}

	if (!progress_was_initialized ||
		current_progress != displayed_progress) {
		progress_item->setData(
			kBatchTaskProgressRole,
			displayed_progress);

		// Delegate 会把该文字绘制到紧凑进度条内；
		// DisplayRole 同时为辅助功能保留百分比信息。
		progress_item->setText(
			tr("%1%")
			.arg(displayed_progress));
	}

	if (error_item->text() != error_message) {
		error_item->setText(error_message);
		error_item->setToolTip(error_message);

		error_item->setIcon(
			error_message.isEmpty()
			? QIcon()
			: style()->standardIcon(
				QStyle::SP_MessageBoxCritical));
	}

	// 不在每次进度回调中扫描整张表。
	// 汇总和按钮状态由状态跃迁调用点统一刷新。
}

void RemoteSamplingValidator::
ApplyBatchTaskResult(
	int row,
	bool completed,
	const QString& output_path,
	int sample_count,
	const QString& completion_time,
	const QString& error_message) {
	if (batch_task_table_widget_ == nullptr ||
		row < 0 ||
		row >=
		batch_task_table_widget_->rowCount()) {
		return;
	}

	QTableWidgetItem* output_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskOutputColumn);

	QTableWidgetItem* sample_count_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskSampleCountColumn);

	QTableWidgetItem* completion_time_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskCompletionTimeColumn);

	if (output_item == nullptr ||
		sample_count_item == nullptr ||
		completion_time_item == nullptr) {
		return;
	}

	// B 返回的路径才是真实生成路径。
	output_item->setText(output_path);
	output_item->setToolTip(output_path);

	sample_count_item->setText(
		QString::number(
			qMax(0, sample_count)));

	completion_time_item->setText(
		completion_time);

	SetBatchTaskStatus(
		row,
		completed
		? sampling::BatchTaskStatus::kCompleted
		: sampling::BatchTaskStatus::kFailed,
		100,
		error_message);

	UpdateBatchButtons();
}

void RemoteSamplingValidator::
HandleRemoveBatchTask() {
	if (batch_task_table_widget_ == nullptr) {
		return;
	}

	const int row =
		batch_task_table_widget_->currentRow();

	if (row < 0) {
		return;
	}

	const sampling::BatchTaskStatus status =
		BatchTaskStatusAt(row);

	if (status !=
		sampling::BatchTaskStatus::kQueued &&
		status !=
		sampling::BatchTaskStatus::kFailed) {
		QMessageBox::warning(
			this,
			tr("不能移除任务"),
			tr("只能移除排队或失败任务。"));

		return;
	}

	batch_task_table_widget_->removeRow(row);
	UpdateBatchButtons();
}

void RemoteSamplingValidator::
HandleClearQueuedBatchTasks() {
	if (batch_task_table_widget_ == nullptr ||
		is_batch_running_) {
		return;
	}

	int queued_count = 0;

	for (int row = 0;
		row < batch_task_table_widget_->rowCount();
		++row) {
		if (BatchTaskStatusAt(row) ==
			sampling::BatchTaskStatus::kQueued) {
			++queued_count;
		}
	}

	if (queued_count == 0) {
		return;
	}

	QMessageBox confirmation_dialog(
		QMessageBox::Warning,
		tr("清空排队任务"),
		tr("将从队列中移除 %1 条尚未运行的任务。\n"
			"成功、失败和正在运行的记录不会被删除。\n\n"
			"此操作无法撤销。")
		.arg(queued_count),
		QMessageBox::NoButton,
		this);

	auto* clear_button =
		confirmation_dialog.addButton(
			tr("清空任务"),
			QMessageBox::DestructiveRole);

	auto* cancel_button =
		confirmation_dialog.addButton(
			tr("取消"),
			QMessageBox::RejectRole);

	UiTheme::SetControlRole(
		clear_button,
		UiTheme::ControlRole::kDanger);

	confirmation_dialog.setDefaultButton(
		cancel_button);

	confirmation_dialog.setEscapeButton(
		cancel_button);

	confirmation_dialog.exec();

	if (confirmation_dialog.clickedButton() !=
		clear_button) {
		return;
	}

	batch_task_table_widget_->setUpdatesEnabled(false);

	// 从后向前删除，避免前面的行号发生变化。
	for (int row =
		batch_task_table_widget_->rowCount() - 1;
		row >= 0;
		--row) {
		if (BatchTaskStatusAt(row) ==
			sampling::BatchTaskStatus::kQueued) {
			batch_task_table_widget_->
				removeRow(row);
		}
	}

	batch_task_table_widget_->setUpdatesEnabled(true);
	batch_task_table_widget_->viewport()->update();

	// 不重置 next_batch_task_id_，保证后续编号不重复。
	UpdateBatchButtons();

	statusBar()->showMessage(
		tr("已清空 %1 条排队任务")
		.arg(queued_count),
		5000);
}

void RemoteSamplingValidator::
HandleStartBatchTasks() {
	if (is_batch_running_ ||
		batch_thread_ != nullptr ||
		batch_task_table_widget_ == nullptr) {
		return;
	}

	sampling::SamplingParameters parameters;
	QStringList errors;
	QHash<QWidget*, QStringList> field_errors;

	// 批处理不要求预览，也不要求当前单研究区已经加载。
	if (!ValidateSamplingParameters(
		&parameters,
		&errors,
		false,
		false,
		&field_errors)) {
		ApplySamplingFieldErrors(field_errors);

		if (sampling_error_label_ != nullptr) {
			sampling_error_label_->setText(
				tr("[批处理参数无效] 请修正：\n• %1")
				.arg(errors.join(
					QStringLiteral("\n• "))));

			UiTheme::SetFeedbackState(
				sampling_error_label_,
				UiTheme::FeedbackState::kError);
		}

		if (task_tab_widget_ != nullptr &&
			sampling_design_page_index_ >= 0) {
			task_tab_widget_->setCurrentIndex(
				sampling_design_page_index_);
		}

		FocusFirstInvalidSamplingField(
			field_errors);

		AppendLog(
			tr("[批处理][参数错误] %1")
			.arg(errors.join(
				QStringLiteral("；"))));

		statusBar()->showMessage(
			tr("批处理参数无效，请修正标记字段"),
			5000);

		return;
	}

	const auto method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	QVector<BatchWorkerTask> worker_tasks;

	for (int row = 0;
		row <
		batch_task_table_widget_->rowCount();
		++row) {
		if (BatchTaskStatusAt(row) !=
			sampling::BatchTaskStatus::kQueued) {
			continue;
		}

		const QTableWidgetItem* id_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskIdColumn);

		const QTableWidgetItem* input_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskInputColumn);

		const QTableWidgetItem* output_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskOutputColumn);

		if (id_item == nullptr ||
			input_item == nullptr ||
			output_item == nullptr) {
			continue;
		}

		BatchWorkerTask task;
		task.task_id =
			id_item->text().toInt();
		task.input_path =
			input_item->text();
		task.planned_output_path =
			output_item->text();
		task.output_directory =
			QFileInfo(
				task.planned_output_path)
			.absolutePath();

		worker_tasks.append(task);
	}

	if (worker_tasks.isEmpty()) {
		QMessageBox::information(
			this,
			tr("没有待执行任务"),
			tr("当前没有处于排队状态的任务。"));

		return;
	}

	// 工作线程只持有只读指针。
	// 批处理期间禁止替换 raster_reader_。
	const sampling::RasterReader* raster_reader =
		raster_reader_.get();

	is_batch_running_ = true;
	UpdateBatchButtons();
	RefreshSamplingDesign();

	batch_thread_ =
		QThread::create(
			[this,
			worker_tasks,
			raster_reader,
			method,
			parameters]() {
				for (
					const BatchWorkerTask& task :
					worker_tasks) {
					// 中断只能发生在两条任务之间。
					// 当前 B 的 Run() 内部不可取消。
					if (QThread::currentThread()->
						isInterruptionRequested()) {
						break;
					}

					// 只把 GUI 修改排队回 GUI 线程。
					QMetaObject::invokeMethod(
						this,
						[this, task]() {
							statusBar()->showMessage(
								tr("正在执行批处理任务 %1……")
								.arg(task.task_id));

							AppendLog(
								tr("[批处理][任务 %1] "
									"开始执行")
								.arg(task.task_id));
						},
						Qt::QueuedConnection);

					QVector<
						sampling::BatchSamplingTask>
						core_tasks;

					// A 按任务 ID 逐条调用 B，便于单条失败后继续执行，
					// 并为每条任务保留独立输出和错误详情。
					const sampling::OperationResult result =
						sampling::BatchSampler::Run(
							raster_reader,
							QStringList()
							<< task.input_path,
							task.output_directory,
							method,
							parameters,
							&core_tasks,
							[this, task](
								const sampling::BatchSamplingTask&
								progress_task) {
									sampling::BatchTaskStatus ui_status =
										progress_task.status;

									int ui_progress =
										qBound(
											0,
											progress_task.progress,
											100);

									// B 的 100% 终态先显示为运行 99%。
									// A 完成输出回读校验后再提交最终完成/失败状态。
									if (ui_status ==
										sampling::BatchTaskStatus::
										kCompleted ||
										ui_status ==
										sampling::BatchTaskStatus::
										kFailed) {
										ui_status =
											sampling::BatchTaskStatus::
											kRunning;

										ui_progress =
											qMin(ui_progress, 99);
									}

									QMetaObject::invokeMethod(
										this,
										[this,
										task_id = task.task_id,
										ui_status,
										ui_progress]() {
											const int row =
												FindBatchTaskRow(
													task_id);

											if (row < 0) {
												return;
											}

											const sampling::BatchTaskStatus
												previous_status =
												BatchTaskStatusAt(row);

											SetBatchTaskStatus(
												row,
												ui_status,
												ui_progress,
												QString());

											if (previous_status != ui_status) {
												UpdateBatchButtons();
											}

											if (ui_status ==
												sampling::BatchTaskStatus::
												kRunning) {
												statusBar()->showMessage(
													tr("任务 %1：%2%")
													.arg(task_id)
													.arg(ui_progress));
											}
										},
										Qt::QueuedConnection);
							});

					bool completed = false;
					int sample_count = 0;

					QString output_path =
						task.planned_output_path;

					QString error_message;

					if (!core_tasks.isEmpty()) {
						const sampling::
							BatchSamplingTask&
							core_task =
							core_tasks.first();

						completed =
							core_task.status ==
							sampling::
							BatchTaskStatus::
							kCompleted;

						sample_count =
							core_task.sample_count;

						if (!core_task.output_path
							.isEmpty()) {
							output_path =
								core_task.output_path;
						}

						error_message =
							core_task.error_message;
					}
					if (completed) {
						QVector<sampling::Sample>
							verified_samples;

						const sampling::OperationResult
							verification_result =
							sampling::SampleIo::ImportCsv(
								output_path,
								&verified_samples);

						if (!verification_result.ok) {
							completed = false;

							error_message =
								tr("输出文件回读校验失败：%1")
								.arg(
									verification_result.message);
						}
						else if (verified_samples.size() !=
							sample_count) {
							completed = false;

							error_message =
								tr("输出样本数不一致："
									"B 返回 %1，文件实际包含 %2。")
								.arg(sample_count)
								.arg(verified_samples.size());
						}
						else {
							QString validation_error;

							if (!ValidateGeneratedSamples(
								method,
								verified_samples,
								&validation_error)) {
								completed = false;

								error_message =
									tr("输出样本内容无效：%1")
									.arg(validation_error);
							}
						}
					}
					if (!completed &&
						error_message.isEmpty()) {
						error_message =
							result.message.isEmpty()
							? tr("批处理失败，"
								"B 未返回错误信息。")
							: result.message;
					}

					const QString completion_time =
						FormatLocalDateTime(
							QDateTime::currentDateTime(),
							QStringLiteral("-"));

					QMetaObject::invokeMethod(
						this,
						[this,
						task,
						completed,
						output_path,
						sample_count,
						completion_time,
						error_message]() {
							const int row =
								FindBatchTaskRow(
									task.task_id);

							if (row < 0) {
								AppendLog(
									tr("[批处理][内部错误] "
										"找不到任务 %1 对应的表格行")
									.arg(task.task_id));

								return;
							}

							ApplyBatchTaskResult(
								row,
								completed,
								output_path,
								sample_count,
								completion_time,
								error_message);

							if (completed) {
								statusBar()->showMessage(
									tr("任务 %1 完成，"
										"样本数 %2")
									.arg(task.task_id)
									.arg(sample_count),
									5000);

								AppendLog(
									tr("[批处理][任务 %1] "
										"完成；样本数=%2；"
										"输出=%3")
									.arg(task.task_id)
									.arg(sample_count)
									.arg(output_path));
							}
							else {
								statusBar()->showMessage(
									tr("任务 %1 失败，"
										"继续执行后续任务")
									.arg(task.task_id),
									5000);

								AppendLog(
									tr("[批处理][任务 %1]"
										"[错误] %2")
									.arg(task.task_id)
									.arg(error_message));
							}
						},
						Qt::QueuedConnection);
				}
			});

	QThread* const started_thread =
		batch_thread_;

	started_thread->setObjectName(
		"batch_sampling_thread");

	// 让主窗口最终拥有线程对象。
	// 析构前仍然必须先 wait()。
	started_thread->setParent(this);

	connect(
		started_thread,
		&QThread::finished,
		this,
		[this, started_thread]() {
			if (batch_thread_ !=
				started_thread) {
				return;
			}

			batch_thread_ = nullptr;
			is_batch_running_ = false;

			UpdateBatchButtons();
			RefreshSamplingDesign();

			statusBar()->showMessage(
				tr("批处理队列执行结束"),
				5000);

			started_thread->deleteLater();
		});

	started_thread->start();
}

void RemoteSamplingValidator::
HandleRetryFailedBatchTasks() {
	if (batch_task_table_widget_ == nullptr ||
		is_batch_running_) {
		return;
	}

	bool has_retried_task = false;

	for (int row = 0;
		row <
		batch_task_table_widget_->rowCount();
		++row) {
		if (BatchTaskStatusAt(row) !=
			sampling::BatchTaskStatus::kFailed) {
			continue;
		}

		QTableWidgetItem* sample_count_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskSampleCountColumn);

		QTableWidgetItem* completion_time_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskCompletionTimeColumn);

		if (sample_count_item != nullptr) {
			sample_count_item->setText(
				QString());
		}

		if (completion_time_item != nullptr) {
			completion_time_item->setText(
				QString());
		}

		// 先明确恢复成排队状态，再重新开始执行。
		// 输出路径继续保留。
		SetBatchTaskStatus(
			row,
			sampling::BatchTaskStatus::kQueued,
			0,
			QString());

		has_retried_task = true;
	}

	if (has_retried_task) {
		UpdateBatchButtons();
		HandleStartBatchTasks();
	}
}

void RemoteSamplingValidator::
HandleShowBatchError() {
	if (batch_task_table_widget_ == nullptr) {
		return;
	}

	const int row =
		batch_task_table_widget_->currentRow();

	if (row < 0) {
		return;
	}

	const QTableWidgetItem* error_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskErrorColumn);

	if (error_item == nullptr) {
		QMessageBox::information(
			this,
			tr("错误详情"),
			tr("所选任务没有错误信息。"));

		return;
	}

	const QString error_text =
		error_item->text();

	if (error_text.isEmpty()) {
		QMessageBox::information(
			this,
			tr("错误详情"),
			tr("所选任务没有错误信息。"));

		return;
	}

	const QTableWidgetItem* task_id_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskIdColumn);

	const QString task_id =
		task_id_item == nullptr
		? tr("未知")
		: task_id_item->text();

	QDialog error_dialog(this);

	error_dialog.setWindowTitle(
		tr("任务 %1 的错误详情")
		.arg(task_id));

	error_dialog.resize(760, 420);
	error_dialog.setMinimumSize(560, 300);
	error_dialog.setSizeGripEnabled(true);
	error_dialog.setWindowFlags(
		error_dialog.windowFlags() |
		Qt::WindowMaximizeButtonHint);

	auto* dialog_layout =
		new QVBoxLayout(&error_dialog);

	auto* prompt_label =
		new QLabel(
			tr("以下为完整错误内容。"
				"可使用 Ctrl+A、Ctrl+C，"
				"或点击“复制全部”。"),
			&error_dialog);

	prompt_label->setWordWrap(true);

	UiTheme::SetTextRole(
		prompt_label,
		UiTheme::TextRole::kSecondary);

	auto* error_text_edit =
		new QPlainTextEdit(
			&error_dialog);

	error_text_edit->setObjectName(
		"batch_error_text_edit");

	error_text_edit->setAccessibleName(
		tr("完整错误内容"));

	error_text_edit->setReadOnly(true);

	error_text_edit->setLineWrapMode(
		QPlainTextEdit::NoWrap);

	// setPlainText 不做截断。
	error_text_edit->setPlainText(
		error_text);

	auto* button_box =
		new QDialogButtonBox(
			&error_dialog);

	auto* copy_button =
		button_box->addButton(
			tr("复制全部"),
			QDialogButtonBox::ActionRole);

	auto* close_button =
		button_box->addButton(
			tr("关闭"),
			QDialogButtonBox::AcceptRole);

	UiTheme::SetControlRole(
		copy_button,
		UiTheme::ControlRole::kSecondary);

	button_box->setFocusProxy(
		close_button);

	connect(
		copy_button,
		&QPushButton::clicked,
		&error_dialog,
		[this, copy_button, error_text]() {
			QApplication::clipboard()->setText(
				error_text);

			copy_button->setText(
				tr("已复制"));
		});

	connect(
		button_box,
		&QDialogButtonBox::accepted,
		&error_dialog,
		&QDialog::accept);

	dialog_layout->addWidget(
		prompt_label);

	dialog_layout->addWidget(
		error_text_edit,
		1);

	dialog_layout->addWidget(
		button_box);

	error_text_edit->setFocus();
	error_dialog.exec();
}

void RemoteSamplingValidator::
UpdateBatchButtons() {
	if (batch_task_table_widget_ == nullptr) {
		return;
	}

	const int total_count =
		batch_task_table_widget_->rowCount();

	int queued_count = 0;
	int running_count = 0;
	int completed_count = 0;
	int failed_count = 0;

	for (int row = 0;
		row < total_count;
		++row) {
		switch (BatchTaskStatusAt(row)) {
		case sampling::BatchTaskStatus::kQueued:
			++queued_count;
			break;

		case sampling::BatchTaskStatus::kRunning:
			++running_count;
			break;

		case sampling::BatchTaskStatus::kCompleted:
			++completed_count;
			break;

		case sampling::BatchTaskStatus::kFailed:
			++failed_count;
			break;
		}
	}

	const int selected_row =
		batch_task_table_widget_->currentRow();

	const QItemSelectionModel* const selection_model =
		batch_task_table_widget_->selectionModel();

	const bool has_selected_row =
		selection_model != nullptr &&
		selection_model->hasSelection() &&
		selected_row >= 0 &&
		selected_row < total_count;

	bool can_remove_selected = false;
	bool selected_has_error = false;
	bool selected_is_failed = false;

	if (has_selected_row) {
		const sampling::BatchTaskStatus status =
			BatchTaskStatusAt(selected_row);

		can_remove_selected =
			status ==
			sampling::BatchTaskStatus::kQueued ||
			status ==
			sampling::BatchTaskStatus::kFailed;

		selected_is_failed =
			status ==
			sampling::BatchTaskStatus::kFailed;

		const QTableWidgetItem* error_item =
			batch_task_table_widget_->item(
				selected_row,
				kBatchTaskErrorColumn);

		selected_has_error =
			error_item != nullptr &&
			!error_item->text().isEmpty();
	}

	const bool has_queued_task =
		queued_count > 0;

	const bool has_failed_task =
		failed_count > 0;

	add_batch_task_button_->setEnabled(
		!is_batch_running_);

	remove_batch_task_button_->setEnabled(
		!is_batch_running_ &&
		can_remove_selected);

	clear_queued_batch_tasks_button_->setEnabled(
		!is_batch_running_ &&
		has_queued_task);

	start_batch_tasks_button_->setEnabled(
		!is_batch_running_ &&
		has_queued_task);

	retry_failed_batch_tasks_button_->setEnabled(
		!is_batch_running_ &&
		has_failed_task);

	show_batch_error_button_->setEnabled(
		has_selected_row &&
		selected_has_error);

	start_batch_tasks_button_->setText(
		is_batch_running_
		? tr("批处理运行中…")
		: tr("开始批处理"));

	if (batch_summary_label_ != nullptr) {
		QString summary_text;

		if (total_count == 0) {
			summary_text =
				tr("队列为空｜点击“添加任务”选择一个或多个研究区，"
					"然后选择输出目录并开始批处理。");
		}
		else {
			summary_text =
				tr("总计 %1｜排队 %2｜运行 %3｜"
					"成功 %4｜失败 %5")
				.arg(total_count)
				.arg(queued_count)
				.arg(running_count)
				.arg(completed_count)
				.arg(failed_count);
		}

		if (selected_is_failed) {
			const QTableWidgetItem* id_item =
				batch_task_table_widget_->item(
					selected_row,
					kBatchTaskIdColumn);

			const QString task_id =
				id_item == nullptr
				? tr("未知")
				: id_item->text();

			summary_text +=
				tr("\n已选择失败任务 %1｜"
					"“查看错误”可复制完整信息；"
					"“重试全部失败任务”会重新执行"
					"所有失败项。")
				.arg(task_id);
		}

		batch_summary_label_->setText(
			summary_text);

		UiTheme::FeedbackState feedback_state =
			UiTheme::FeedbackState::kNone;

		if (failed_count > 0) {
			feedback_state =
				UiTheme::FeedbackState::kError;
		}
		else if (running_count > 0) {
			feedback_state =
				UiTheme::FeedbackState::kWarning;
		}
		else if (total_count > 0 &&
			completed_count == total_count) {
			feedback_state =
				UiTheme::FeedbackState::kSuccess;
		}

		UiTheme::SetFeedbackState(
			batch_summary_label_,
			feedback_state);
	}

	if (batch_availability_label_ != nullptr) {
		batch_availability_label_->setVisible(
			is_batch_running_);

		if (is_batch_running_) {
			batch_availability_label_->setText(
				tr("批处理正在运行｜为保证线程读取的"
					"工程、分类图和抽样参数保持一致，"
					"添加、移除、清空、重试、"
					"工程切换和参数编辑暂不可用；"
					"队列结束后会自动恢复。"
					"查看已有错误仍可使用。"));
		}
	}

	const QString running_disabled_reason =
		tr("批处理运行期间暂不可用；"
			"队列结束后会自动恢复。");

	add_batch_task_button_->setToolTip(
		is_batch_running_
		? running_disabled_reason
		: tr("选择一个或多个研究区并添加到队列。"));

	remove_batch_task_button_->setToolTip(
		is_batch_running_
		? running_disabled_reason
		: !has_selected_row
		? tr("请先选择一条排队或失败任务。")
		: !can_remove_selected
		? tr("只有排队或失败任务可以移除。")
		: tr("从队列中移除当前所选任务。"));

	clear_queued_batch_tasks_button_->setToolTip(
		is_batch_running_
		? running_disabled_reason
		: has_queued_task
		? tr("清空所有排队任务；执行前会要求确认。")
		: tr("当前没有可清空的排队任务。"));

	start_batch_tasks_button_->setToolTip(
		is_batch_running_
		? tr("当前批处理队列正在执行。")
		: has_queued_task
		? tr("使用当前抽样参数执行所有排队任务。")
		: tr("请先添加任务，或将失败任务重新排队。"));

	retry_failed_batch_tasks_button_->setToolTip(
		is_batch_running_
		? running_disabled_reason
		: has_failed_task
		? tr("将所有失败任务恢复为排队状态并重新执行。")
		: tr("当前没有失败任务。"));

	show_batch_error_button_->setToolTip(
		selected_has_error
		? tr("打开完整错误内容，可复制或最大化查看。")
		: tr("请选择一条包含错误信息的失败任务。"));

	// 批处理期间禁止工程切换，防止清空任务表或替换
	// 工作线程正在读取的分类图、研究区和抽样参数。
	if (new_task_action_ != nullptr) {
		new_task_action_->setEnabled(
			!is_batch_running_);
	}

	if (open_task_action_ != nullptr) {
		open_task_action_->setEnabled(
			!is_batch_running_);
	}

	if (add_classification_map_action_ != nullptr) {
		add_classification_map_action_->setEnabled(
			!is_batch_running_);
	}
	if (add_study_area_action_ != nullptr) {
		add_study_area_action_->setEnabled(
			!is_batch_running_);
	}

	if (import_sample_points_action_ != nullptr) {
		import_sample_points_action_->setEnabled(
			!is_batch_running_);
	}
	if (sampling_method_combo_box_ != nullptr) {
		sampling_method_combo_box_->setEnabled(
			!is_batch_running_ &&
			!is_sampling_busy_);
	}

	if (sampling_parameter_stack_ != nullptr) {
		sampling_parameter_stack_->setEnabled(
			!is_batch_running_ &&
			!is_sampling_busy_);
	}

	if (sampling_preview_stack_ != nullptr) {
		sampling_preview_stack_->setEnabled(
			!is_batch_running_ &&
			!is_sampling_busy_);
	}
}
