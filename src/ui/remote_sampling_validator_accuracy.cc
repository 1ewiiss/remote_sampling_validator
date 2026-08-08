#include "src/ui/remote_sampling_validator.h"
#include "src/ui/remote_sampling_validator_internal.h"
#include "src/ui/ui_theme.h"
#include "src/core/accuracy_calculator.h"
#include "src/core/report_exporter.h"
#include "src/core/result_package_exporter.h"

#include <algorithm>
#include <cmath>

#include <QtCore/QDateTime>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QWidget>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QGridLayout>

using remote_sampling_validator_internal::AccuracyClassDisplayText;
using remote_sampling_validator_internal::AccuracySampleSelection;
using remote_sampling_validator_internal::FormatAccuracyMetric;
using remote_sampling_validator_internal::FormatLocalDateTime;
using remote_sampling_validator_internal::HasAccuracyReportData;
using remote_sampling_validator_internal::IsSampleEligibleForAccuracy;
using remote_sampling_validator_internal::ResolveSampleSetSamplingMethod;
using remote_sampling_validator_internal::SelectSamplesForAccuracy;
using remote_sampling_validator_internal::SortableNumericTableWidgetItem;
using remote_sampling_validator_internal::ValidateAccuracyReport;
using remote_sampling_validator_internal::SelectCsvExportPath;
using remote_sampling_validator_internal::TaskStateToJson;

void RemoteSamplingValidator::
CreateAccuracyEvaluationPage() {
	auto* page =
		new QWidget(task_tab_widget_);

	page->setObjectName(
		"accuracy_evaluation_page");

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(
		12, 12, 12, 12);

	page_layout->setSpacing(8);

	auto* top_layout =
		new QHBoxLayout();

	auto* title_label =
		new QLabel(
			tr("精度评价报告"),
			page);

	UiTheme::SetTextRole(
		title_label,
		UiTheme::TextRole::kPageTitle);

	generate_accuracy_report_button_ =
		new QPushButton(
			tr("生成精度报告"),
			page);
	generate_accuracy_report_button_->setObjectName(
		"generate_accuracy_report_button");
	UiTheme::SetControlRole(
		generate_accuracy_report_button_,
		UiTheme::ControlRole::kPrimary);

	top_layout->addWidget(title_label);
	top_layout->addStretch();
	top_layout->addWidget(
		generate_accuracy_report_button_);
	

	page_layout->addLayout(top_layout);

	accuracy_empty_state_label_ =
		new QLabel(
			tr("暂无有效精度报告。"
				"请先完成样本确认并生成报告。"),
			page);

	accuracy_empty_state_label_->
		setObjectName(
			"accuracy_empty_state_label");

	accuracy_empty_state_label_->
		setAlignment(Qt::AlignCenter);

	accuracy_empty_state_label_->
		setWordWrap(true);

	UiTheme::SetTextRole(
		accuracy_empty_state_label_,
		UiTheme::TextRole::kSecondary);

	UiTheme::SetSurfaceRole(
		accuracy_empty_state_label_,
		UiTheme::SurfaceRole::kAlternate);

	page_layout->addWidget(
		accuracy_empty_state_label_);

	auto* summary_group_box =
		new QGroupBox(
			tr("总体摘要"),
			page);

	auto* summary_layout =
		new QVBoxLayout(
			summary_group_box);

	accuracy_summary_label_ =
		new QLabel(
			tr("总体精度：—　Kappa：—"),
			summary_group_box);

	accuracy_summary_label_->
		setObjectName(
			"accuracy_summary_label");

	accuracy_summary_label_->
		setWordWrap(true);

	summary_layout->addWidget(
		accuracy_summary_label_);

	page_layout->addWidget(
		summary_group_box);

	auto* matrix_title_label =
		new QLabel(
			tr("混淆矩阵"
				"（行为真实类别，列为分类类别）"),
			page);

	UiTheme::SetTextRole(
		matrix_title_label,
		UiTheme::TextRole::kSectionTitle);

	page_layout->addWidget(
		matrix_title_label);

	confusion_matrix_table_widget_ =
		new QTableWidget(page);

	confusion_matrix_table_widget_->
		setObjectName(
			"confusion_matrix_table_widget");

	confusion_matrix_table_widget_->
		setEditTriggers(
			QAbstractItemView::NoEditTriggers);

	confusion_matrix_table_widget_->
		setSelectionMode(
			QAbstractItemView::SingleSelection);

	confusion_matrix_table_widget_->
		setAlternatingRowColors(true);
	confusion_matrix_table_widget_->
		setWordWrap(false);

	confusion_matrix_table_widget_->
		setTextElideMode(Qt::ElideNone);

	confusion_matrix_table_widget_->
		setHorizontalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	confusion_matrix_table_widget_->
		setVerticalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	confusion_matrix_table_widget_->
		horizontalHeader()->setStretchLastSection(false);

	confusion_matrix_table_widget_->
		horizontalHeader()->setMinimumSectionSize(70);

	confusion_matrix_table_widget_->
		verticalHeader()->setMinimumSectionSize(28);

	page_layout->addWidget(
		confusion_matrix_table_widget_,
		2);

	auto* class_metrics_title_label =
		new QLabel(
			tr("每类指标"),
			page);

	UiTheme::SetTextRole(
		class_metrics_title_label,
		UiTheme::TextRole::kSectionTitle);

	page_layout->addWidget(
		class_metrics_title_label);

	class_accuracy_table_widget_ =
		new QTableWidget(page);

	class_accuracy_table_widget_->
		setObjectName(
			"class_accuracy_table_widget");

	class_accuracy_table_widget_->
		setColumnCount(5);

	class_accuracy_table_widget_->
		setHorizontalHeaderLabels(
			QStringList()
			<< tr("类别")
			<< tr("用户精度")
			<< tr("生产者精度")
			<< tr("样本数")
			<< tr("错误数"));

	class_accuracy_table_widget_->
		setEditTriggers(
			QAbstractItemView::NoEditTriggers);

	class_accuracy_table_widget_->
		setSelectionBehavior(
			QAbstractItemView::SelectRows);

	class_accuracy_table_widget_->
		setAlternatingRowColors(true);

	class_accuracy_table_widget_->
		setSortingEnabled(true);

	class_accuracy_table_widget_->
		setWordWrap(false);

	class_accuracy_table_widget_->
		setTextElideMode(Qt::ElideNone);

	class_accuracy_table_widget_->
		setHorizontalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	class_accuracy_table_widget_->
		setVerticalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	class_accuracy_table_widget_->
		verticalHeader()->setVisible(false);

	class_accuracy_table_widget_->
		horizontalHeader()->setStretchLastSection(false);

	class_accuracy_table_widget_->
		horizontalHeader()->setMinimumSectionSize(80);

	class_accuracy_table_widget_->
		horizontalHeader()->setSectionResizeMode(
			QHeaderView::ResizeToContents);

	page_layout->addWidget(
		class_accuracy_table_widget_,
		1);
	auto* result_exports_group_box =
		new QGroupBox(
			tr("成果导出"),
			page);

	result_exports_group_box->setObjectName(
		"result_exports_group_box");

	auto* result_exports_layout =
		new QGridLayout(
			result_exports_group_box);

	export_samples_result_button_ =
		new QPushButton(
			tr("导出抽样点 CSV"),
			result_exports_group_box);

	export_interpretation_results_button_ =
		new QPushButton(
			tr("导出解译结果 CSV"),
			result_exports_group_box);

	export_accuracy_report_button_ =
		new QPushButton(
			tr("导出精度评价 CSV"),
			result_exports_group_box);

	export_result_package_button_ =
		new QPushButton(
			tr("一键导出成果包"),
			result_exports_group_box);

	export_samples_result_button_->setObjectName(
		"export_samples_result_button");

	export_interpretation_results_button_->setObjectName(
		"export_interpretation_results_button");

	export_accuracy_report_button_->setObjectName(
		"export_accuracy_report_button");

	export_result_package_button_->setObjectName(
		"export_result_package_button");

	UiTheme::SetControlRole(
		export_samples_result_button_,
		UiTheme::ControlRole::kSecondary);

	UiTheme::SetControlRole(
		export_interpretation_results_button_,
		UiTheme::ControlRole::kSecondary);

	UiTheme::SetControlRole(
		export_accuracy_report_button_,
		UiTheme::ControlRole::kSecondary);

	UiTheme::SetControlRole(
		export_result_package_button_,
		UiTheme::ControlRole::kPrimary);

	result_exports_layout->addWidget(
		export_samples_result_button_, 0, 0);

	result_exports_layout->addWidget(
		export_interpretation_results_button_, 0, 1);

	result_exports_layout->addWidget(
		export_accuracy_report_button_, 1, 0);

	result_exports_layout->addWidget(
		export_result_package_button_, 1, 1);

	result_exports_layout->setColumnStretch(0, 1);
	result_exports_layout->setColumnStretch(1, 1);

	page_layout->addWidget(
		result_exports_group_box);

	connect(
		generate_accuracy_report_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleGenerateAccuracyReport);

	connect(
		export_samples_result_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleExportSamplePoints);

	connect(
		export_interpretation_results_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleExportInterpretationResults);

	connect(
		export_accuracy_report_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleExportAccuracyReport);

	connect(
		export_result_package_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleExportResultPackage);

	accuracy_evaluation_page_index_ =
		task_tab_widget_->addTab(
			page,
			tr("精度评价"));

	RefreshAccuracyEvaluationPage();
}

void RemoteSamplingValidator::
RefreshAccuracyEvaluationPage() {
	if (accuracy_empty_state_label_ == nullptr ||
		accuracy_summary_label_ == nullptr ||
		confusion_matrix_table_widget_ == nullptr ||
		class_accuracy_table_widget_ == nullptr ||
		generate_accuracy_report_button_ == nullptr ||
		export_samples_result_button_ == nullptr ||
		export_interpretation_results_button_ == nullptr ||
		export_accuracy_report_button_ == nullptr ||
		export_result_package_button_ == nullptr) {
		return;
	}

	generate_accuracy_report_button_->setEnabled(true);

	const bool has_report_data =
		HasAccuracyReportData(
			task_state_.accuracy_report);

	const sampling::ResultExportAvailability availability =
		sampling::ResultPackageExporter::Availability(
			task_state_.samples,
			has_report_data &&
			task_state_.has_valid_accuracy_report);

	export_samples_result_button_->setEnabled(
		availability.can_export_samples);

	export_interpretation_results_button_->setEnabled(
		availability.can_export_interpretations);

	export_accuracy_report_button_->setEnabled(
		availability.can_export_accuracy);

	export_result_package_button_->setEnabled(
		availability.can_export_package);
	export_samples_result_button_->setToolTip(
		availability.can_export_samples
		? tr("导出当前任务的全部抽样点。")
		: tr("当前任务没有可导出的抽样点。"));

	export_interpretation_results_button_->setToolTip(
		availability.can_export_interpretations
		? tr("仅导出已完成解译的样本，自动排除 Pending 样本。")
		: tr("当前没有已完成解译的样本。"));

	export_accuracy_report_button_->setToolTip(
		availability.can_export_accuracy
		? tr("导出当前有效的精度评价报告。")
		: tr("当前没有有效的精度报告，请先生成或重新生成报告。"));

	QString package_tooltip;

	if (task_state_.samples.isEmpty()) {
		package_tooltip =
			tr("当前任务没有抽样点，无法导出成果包。");
	}
	else if (!availability.can_export_interpretations) {
		package_tooltip =
			tr("当前没有已完成解译的样本，无法导出成果包。");
	}
	else if (!availability.can_export_accuracy) {
		package_tooltip =
			tr("导出时将先生成最新精度报告，再创建四文件成果包。");
	}
	else {
		package_tooltip =
			tr("导出抽样点、解译结果、精度报告和工程文件。");
	}

	export_result_package_button_->setToolTip(
		package_tooltip);
	if (!has_report_data) {
		accuracy_empty_state_label_->setVisible(true);
		UiTheme::SetFeedbackState(
			accuracy_empty_state_label_,
			UiTheme::FeedbackState::kNone);

		accuracy_summary_label_->setText(
			tr("总体精度：—　Kappa：—"));

		confusion_matrix_table_widget_->clear();
		confusion_matrix_table_widget_->setRowCount(0);
		confusion_matrix_table_widget_->setColumnCount(0);

		class_accuracy_table_widget_->clearContents();
		class_accuracy_table_widget_->setRowCount(0);
		return;
	}

	if (!task_state_.has_valid_accuracy_report) {
		accuracy_empty_state_label_->setVisible(true);
		accuracy_empty_state_label_->setText(
			tr("当前显示的是旧报告，"
				"样本已经发生变化，请重新生成。"));
		UiTheme::SetFeedbackState(
			accuracy_empty_state_label_,
			UiTheme::FeedbackState::kStale);
	}
	else {
		UiTheme::SetFeedbackState(
			accuracy_empty_state_label_,
			UiTheme::FeedbackState::kNone);

		accuracy_empty_state_label_->setVisible(false);
	}

	DisplayAccuracyReport(
		task_state_.accuracy_report);
}

void RemoteSamplingValidator::
DisplayAccuracyReport(
	const sampling::AccuracyReport& report) {
	if (confusion_matrix_table_widget_ ==
		nullptr ||
		class_accuracy_table_widget_ ==
		nullptr ||
		accuracy_summary_label_ ==
		nullptr) {
		return;
	}

	const int class_count =
		report.class_list.size();

	// 只验证 B 返回的数据结构，不计算任何精度公式。
	if (class_count <= 0 ||
		report.confusion_matrix.size() !=
		class_count) {
		ClearAccuracyReport(
			tr("报告结构无效：类别列表或"
				"混淆矩阵为空。"));
		return;
	}

	for (const QVector<int>& matrix_row :
		report.confusion_matrix) {
		if (matrix_row.size() !=
			class_count) {
			ClearAccuracyReport(
				tr("报告结构无效："
					"混淆矩阵不是方阵。"));
			return;
		}
	}

	const QString generate_time =
		FormatLocalDateTime(
			report.generate_time,
			tr("未知"));

	// 直接显示 B 返回的总体精度和 Kappa，
	// 不乘 100，不重新计算。
	accuracy_summary_label_->setText(
		tr("总体精度：%1　Kappa：%2\n"
			"总样本数：%3　精度有效样本：%4　"
			"生成时间：%5")
		.arg(FormatAccuracyMetric(
			report.overall_accuracy))
		.arg(FormatAccuracyMetric(
			report.kappa))
		.arg(report.total_samples)
		.arg(report.confirmed_samples)
		.arg(generate_time));

	// clear() 后重新设置完整尺寸和表头，
	// 保证第二次显示时整体替换，而不是追加。
	confusion_matrix_table_widget_->clear();

	confusion_matrix_table_widget_->
		setRowCount(class_count);

	confusion_matrix_table_widget_->
		setColumnCount(class_count);

	QStringList classified_class_labels;
	QStringList ground_truth_class_labels;

	for (int class_id : report.class_list) {
		const QString class_text =
			AccuracyClassDisplayText(
				report,
				class_id);

		classified_class_labels.append(
			tr("分类：%1").arg(class_text));

		ground_truth_class_labels.append(
			tr("真实：%1").arg(class_text));
	}

	confusion_matrix_table_widget_->
		setHorizontalHeaderLabels(
			classified_class_labels);

	confusion_matrix_table_widget_->
		setVerticalHeaderLabels(
			ground_truth_class_labels);

	for (int class_index = 0;
		class_index < report.class_list.size();
		++class_index) {
		const int class_id =
			report.class_list.at(class_index);

		const QString class_text =
			AccuracyClassDisplayText(
				report,
				class_id);

		QTableWidgetItem* horizontal_item =
			confusion_matrix_table_widget_->
			horizontalHeaderItem(class_index);

		QTableWidgetItem* vertical_item =
			confusion_matrix_table_widget_->
			verticalHeaderItem(class_index);

		if (horizontal_item != nullptr) {
			horizontal_item->setToolTip(
				tr("分类结果类别：%1")
				.arg(class_text));
		}

		if (vertical_item != nullptr) {
			vertical_item->setToolTip(
				tr("真实类别：%1")
				.arg(class_text));
		}
	}

	for (int row = 0;
		row < class_count;
		++row) {
		for (int column = 0;
			column < class_count;
			++column) {
			const int value =
				report.confusion_matrix
				.at(row)
				.at(column);

			auto* item =
				new QTableWidgetItem(
					QString::number(value));

			item->setTextAlignment(
				Qt::AlignCenter);

			item->setToolTip(
				tr("真实类别：%1\n"
					"分类类别：%2\n"
					"样本数：%3")
				.arg(
					AccuracyClassDisplayText(
						report,
						report.class_list.at(row)))
				.arg(
					AccuracyClassDisplayText(
						report,
						report.class_list.at(column)))
				.arg(value));

			confusion_matrix_table_widget_->
				setItem(
					row,
					column,
					item);
		}
	}

	confusion_matrix_table_widget_->
		horizontalHeader()->
		setSectionResizeMode(
			QHeaderView::ResizeToContents);
	confusion_matrix_table_widget_->
		verticalHeader()->setSectionResizeMode(
			QHeaderView::ResizeToContents);

	const bool sorting_enabled =
		class_accuracy_table_widget_->
		isSortingEnabled();

	// 填表时必须暂时关闭排序，否则 setItem() 过程中
	// 行可能移动，导致不同列写进错误的类别行。
	class_accuracy_table_widget_->
		setSortingEnabled(false);

	class_accuracy_table_widget_->
		clearContents();

	class_accuracy_table_widget_->
		setRowCount(class_count);

	for (int row = 0;
		row < class_count;
		++row) {
		const int class_id =
			report.class_list.at(row);

		qint64 sample_count = 0;

		for (int value :
		report.confusion_matrix.at(row)) {
			sample_count += value;
		}

		const qint64 correct_count =
			report.confusion_matrix
			.at(row)
			.at(row);

		const qint64 error_count =
			qMax<qint64>(
				0,
				sample_count - correct_count);

		const bool has_user_accuracy =
			report.user_accuracy.contains(class_id);

		const bool has_producer_accuracy =
			report.producer_accuracy.contains(class_id);

		const double user_accuracy_value =
			has_user_accuracy
			? report.user_accuracy.value(class_id)
			: 0.0;

		const double producer_accuracy_value =
			has_producer_accuracy
			? report.producer_accuracy.value(class_id)
			: 0.0;

		const QString class_text =
			AccuracyClassDisplayText(
				report,
				class_id);

		auto* class_item =
			new SortableNumericTableWidgetItem(
				class_text,
				class_id);

		auto* user_accuracy_item =
			new SortableNumericTableWidgetItem(
				has_user_accuracy
				? FormatAccuracyMetric(
					user_accuracy_value)
				: tr("—"),
				user_accuracy_value,
				has_user_accuracy);

		auto* producer_accuracy_item =
			new SortableNumericTableWidgetItem(
				has_producer_accuracy
				? FormatAccuracyMetric(
					producer_accuracy_value)
				: tr("—"),
				producer_accuracy_value,
				has_producer_accuracy);

		auto* sample_count_item =
			new SortableNumericTableWidgetItem(
				QString::number(sample_count),
				static_cast<double>(sample_count));

		auto* error_count_item =
			new SortableNumericTableWidgetItem(
				QString::number(error_count),
				static_cast<double>(error_count));

		const QList<QTableWidgetItem*> items = {
			class_item,
			user_accuracy_item,
			producer_accuracy_item,
			sample_count_item,
			error_count_item,
		};

		for (QTableWidgetItem* item : items) {
			item->setTextAlignment(
				Qt::AlignCenter);
		}

		class_item->setToolTip(
			tr("类别：%1")
			.arg(class_text));

		user_accuracy_item->setToolTip(
			has_user_accuracy
			? tr("用户精度：%1")
			.arg(FormatAccuracyMetric(
				user_accuracy_value))
			: tr("该类别的分类结果列合计为 0，"
				"用户精度无定义。"));

		producer_accuracy_item->setToolTip(
			has_producer_accuracy
			? tr("生产者精度：%1")
			.arg(FormatAccuracyMetric(
				producer_accuracy_value))
			: tr("该类别的真实类别行合计为 0，"
				"生产者精度无定义。"));

		sample_count_item->setToolTip(
			tr("真实类别为 %1 的样本总数：%2")
			.arg(class_text)
			.arg(sample_count));

		error_count_item->setToolTip(
			tr("真实类别为 %1、但分类错误的样本数：%2")
			.arg(class_text)
			.arg(error_count));

		class_accuracy_table_widget_->
			setItem(row, 0, class_item);

		class_accuracy_table_widget_->
			setItem(row, 1, user_accuracy_item);

		class_accuracy_table_widget_->
			setItem(row, 2, producer_accuracy_item);

		class_accuracy_table_widget_->
			setItem(row, 3, sample_count_item);

		class_accuracy_table_widget_->
			setItem(row, 4, error_count_item);
	}

	class_accuracy_table_widget_->
		setSortingEnabled(sorting_enabled);
}

void RemoteSamplingValidator::
InvalidateAccuracyReport(
	const QString& reason) {
	const bool had_report =
		HasAccuracyReportData(
			task_state_.accuracy_report);

	// 保留旧报告对象，但不再允许它被视为当前有效报告。
	task_state_.has_valid_accuracy_report =
		false;

	RefreshAccuracyEvaluationPage();

	if (accuracy_empty_state_label_ != nullptr &&
		!reason.trimmed().isEmpty()) {
		accuracy_empty_state_label_->setText(
			tr("旧报告已失效：%1")
			.arg(reason));
	}

	if (had_report) {
		AppendLog(
			tr("[精度评价][旧报告] %1")
			.arg(reason));

		statusBar()->showMessage(
			tr("旧精度报告已失效，请重新生成"),
			5000);
	}
}

void RemoteSamplingValidator::
ClearAccuracyReport(
	const QString& reason) {
	task_state_.accuracy_report =
		sampling::AccuracyReport();

	task_state_.has_valid_accuracy_report =
		false;

	task_state_.report_path.clear();

	RefreshAccuracyEvaluationPage();

	if (accuracy_empty_state_label_ != nullptr &&
		!reason.trimmed().isEmpty()) {
		accuracy_empty_state_label_->setText(
			reason);
	}
}

void RemoteSamplingValidator::
HandleGenerateAccuracyReport() {
	if (task_state_.samples.isEmpty()) {
		QMessageBox::warning(
			this,
			tr("无法生成精度报告"),
			tr("当前任务没有样本。"));

		AppendLog(
			tr("[精度评价][错误] 当前任务没有样本。"));

		statusBar()->showMessage(
			tr("精度报告生成失败：没有样本"),
			5000);
		return;
	}

	const AccuracySampleSelection selection =
		SelectSamplesForAccuracy(
			task_state_.samples);

	const QString filter_summary =
		tr("有效=%1；排除 Pending=%2；"
			"无效 ground_truth_label=%3；"
			"质量 E=%4；无效 classified_label=%5")
		.arg(selection.eligible_samples.size())
		.arg(selection.pending_count)
		.arg(selection.invalid_ground_truth_count)
		.arg(selection.quality_e_count)
		.arg(selection.invalid_classified_label_count);

	AppendLog(
		tr("[精度评价] 样本过滤完成；%1")
		.arg(filter_summary));

	if (selection.eligible_samples.isEmpty()) {
		const QString message =
			tr("没有符合精度评价规则的样本。\n\n%1")
			.arg(filter_summary);

		QMessageBox::warning(
			this,
			tr("无法生成精度报告"),
			message);

		AppendLog(
			tr("[精度评价][错误] %1")
			.arg(message));

		statusBar()->showMessage(
			tr("精度报告生成失败：没有有效确认样本"),
			5000);
		return;
	}

	// 失败提示只能更新提示、日志和状态栏，
	// 不能修改 task_state_.accuracy_report。
	const auto show_generation_failure =
		[this](const QString& message) {
		QMessageBox::critical(
			this,
			tr("精度报告生成失败"),
			message);

		AppendLog(
			tr("[精度评价][错误] %1")
			.arg(message));

		statusBar()->showMessage(
			tr("精度报告生成失败，已保留旧报告"),
			5000);
		};

	sampling::AccuracyReport next_report;

	const sampling::OperationResult result =
		RequestAccuracyReportFromStudentB(
			selection.eligible_samples,
			&next_report);

	if (!result.ok) {
		// 不调用 InvalidateAccuracyReport()，
		// 不清空旧报告，也不提交 next_report。
		show_generation_failure(result.message);
		return;
	}

	// 这些是 A 掌握的任务元数据。
	next_report.task_name =
		task_state_.task_name;
	next_report.raster_path =
		task_state_.classification_map_path;
	next_report.roi_path =
		task_state_.study_area_path;
	next_report.sampling_method =
		ResolveSampleSetSamplingMethod(
			selection.eligible_samples);
	next_report.total_samples =
		task_state_.samples.size();
	next_report.confirmed_samples =
		selection.eligible_samples.size();

	if (!next_report.generate_time.isValid()) {
		next_report.generate_time =
			QDateTime::currentDateTimeUtc();
	}

	QString report_error;

	// 先完整验证临时报告。验证失败仍保留旧报告。
	if (!ValidateAccuracyReport(
		next_report,
		selection.eligible_samples.size(),
		&report_error)) {
		show_generation_failure(
			tr("同学 B 返回的报告结构无效：%1")
			.arg(report_error));
		return;
	}

	// 只有 B 成功且报告结构完整后，才能一次性提交。
	task_state_.accuracy_report =
		std::move(next_report);

	task_state_.has_valid_accuracy_report =
		true;

	task_state_.report_path.clear();

	// 一次刷新摘要、矩阵和分类指标。
	RefreshAccuracyEvaluationPage();
	MarkDirty();

	AppendLog(
		tr("[精度评价] 报告生成成功；"
			"总样本数=%1；精度有效样本=%2；"
			"总体精度=%3；Kappa=%4")
		.arg(task_state_.accuracy_report.total_samples)
		.arg(task_state_.accuracy_report.confirmed_samples)
		.arg(FormatAccuracyMetric(
			task_state_.accuracy_report.overall_accuracy))
		.arg(FormatAccuracyMetric(
			task_state_.accuracy_report.kappa)));

	statusBar()->showMessage(
		tr("精度报告生成成功，有效样本 %1 个")
		.arg(
			task_state_.accuracy_report.confirmed_samples),
		5000);
}
void RemoteSamplingValidator::
HandleExportInterpretationResults() {
	if (!MaybeResolveUnsavedReview()) {
		return;
	}

	const sampling::ResultExportAvailability availability =
		sampling::ResultPackageExporter::Availability(
			task_state_.samples,
			task_state_.has_valid_accuracy_report);

	if (!availability.can_export_interpretations) {
		QMessageBox::warning(
			this,
			tr("无法导出解译结果"),
			tr("当前没有已完成解译的样本。"));
		return;
	}

	QString initial_directory;
	if (!task_state_.sample_path.isEmpty()) {
		initial_directory =
			QFileInfo(task_state_.sample_path)
			.absolutePath();
	}
	else if (!current_project_path_.isEmpty()) {
		initial_directory =
			QFileInfo(current_project_path_)
			.absolutePath();
	}

	QString file_path =
		SelectCsvExportPath(
			this,
			tr("导出解译结果 CSV"),
			initial_directory);

	if (file_path.isEmpty()) {
		return;
	}

	if (!file_path.endsWith(
		QStringLiteral(".csv"),
		Qt::CaseInsensitive)) {
		file_path += QStringLiteral(".csv");
	}

	const QString absolute_path =
		QFileInfo(file_path).absoluteFilePath();
	int exported_count = 0;
	const sampling::OperationResult result =
		sampling::ResultPackageExporter::
		ExportInterpretationCsv(
			task_state_.samples,
			absolute_path,
			&exported_count);

	if (!result.ok) {
		const QString display_path =
			QDir::toNativeSeparators(
				absolute_path);
		QMessageBox::critical(
			this,
			tr("解译结果导出失败"),
			tr("无法导出到：\n%1\n\n原因：%2")
			.arg(display_path, result.message));
		AppendLog(
			tr("[解译结果][错误] 导出失败；路径=%1；原因=%2")
			.arg(display_path, result.message));
		statusBar()->showMessage(
			tr("解译结果导出失败"),
			5000);
		return;
	}

	const int pending_count =
		task_state_.samples.size() - exported_count;
	const QString display_path =
		QDir::toNativeSeparators(
			absolute_path);
	const QString summary =
		tr("解译结果已导出。\n\n路径：%1\n已导出：%2\nPending：%3")
		.arg(display_path)
		.arg(exported_count)
		.arg(pending_count);

	AppendLog(
		tr("[解译结果] CSV 导出成功；路径=%1；已导出=%2；Pending=%3")
		.arg(display_path)
		.arg(exported_count)
		.arg(pending_count));
	QMessageBox::information(
		this,
		tr("解译结果导出完成"),
		summary);
	statusBar()->showMessage(
		tr("已导出 %1 条解译结果，排除 %2 条 Pending 样本")
		.arg(exported_count)
		.arg(pending_count),
		5000);
}
void RemoteSamplingValidator::
HandleExportAccuracyReport() {
	if (!task_state_.has_valid_accuracy_report ||
		!HasAccuracyReportData(
			task_state_.accuracy_report)) {
		QMessageBox::warning(
			this,
			tr("无法导出精度报告"),
			tr("当前没有有效的精度报告，"
				"请先重新生成报告。"));
		return;
	}

	QString initial_path;

	if (!task_state_.report_path.isEmpty()) {
		initial_path =
			task_state_.report_path;
	}
	else if (!current_project_path_.isEmpty()) {
		initial_path =
			QFileInfo(current_project_path_)
			.absolutePath();
	}

	QString file_path =
		SelectCsvExportPath(
			this,
			tr("导出精度报告"),
			initial_path);

	// 用户取消时不写日志、不修改 report_path，
	// 也不改变报告有效状态。
	if (file_path.isEmpty()) {
		return;
	}

	if (!file_path.endsWith(
		QStringLiteral(".csv"),
		Qt::CaseInsensitive)) {
		file_path +=
			QStringLiteral(".csv");
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	const sampling::OperationResult result =
		sampling::ReportExporter::ExportCsv(
			task_state_.accuracy_report,
			absolute_path);

	if (!result.ok) {
		QMessageBox::critical(
			this,
			tr("精度报告导出失败"),
			tr("无法导出到：\n%1\n\n原因：%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		AppendLog(
			tr("[精度评价][错误] 报告导出失败；"
				"路径=%1；原因=%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		statusBar()->showMessage(
			tr("精度报告导出失败"),
			5000);

		// 失败时不能更新 report_path。
		return;
	}

	// 只有文件写入并提交成功后，才更新工程状态。
	task_state_.report_path =
		absolute_path;

	MarkDirty();

	const QString display_path =
		QDir::toNativeSeparators(
			absolute_path);

	AppendLog(
		tr("[精度评价] 报告导出成功：%1")
		.arg(display_path));

	statusBar()->showMessage(
		tr("精度报告导出成功"),
		5000);
}
void RemoteSamplingValidator::
HandleExportResultPackage() {
	if (!MaybeResolveUnsavedReview()) {
		return;
	}

	const sampling::ResultExportAvailability availability =
		sampling::ResultPackageExporter::Availability(
			task_state_.samples,
			task_state_.has_valid_accuracy_report);

	if (!availability.can_export_package) {
		QMessageBox::warning(
			this,
			tr("无法导出成果包"),
			task_state_.samples.isEmpty()
			? tr("当前任务没有抽样点。")
			: tr("当前没有已完成解译的样本。"));
		return;
	}

	QString initial_directory;
	if (!current_project_path_.isEmpty()) {
		initial_directory =
			QFileInfo(current_project_path_)
			.absolutePath();
	}
	else if (!task_state_.sample_path.isEmpty()) {
		initial_directory =
			QFileInfo(task_state_.sample_path)
			.absolutePath();
	}

	const QString parent_directory =
		QFileDialog::getExistingDirectory(
			this,
			tr("选择成果包保存目录"),
			initial_directory);

	if (parent_directory.isEmpty()) {
		return;
	}

	if (!task_state_.has_valid_accuracy_report ||
		!HasAccuracyReportData(
			task_state_.accuracy_report)) {
		HandleGenerateAccuracyReport();
		if (!task_state_.has_valid_accuracy_report ||
			!HasAccuracyReportData(
				task_state_.accuracy_report)) {
			return;
		}
	}

	sampling::ResultPackageSummary summary;
	const sampling::OperationResult result =
		sampling::ResultPackageExporter::ExportPackage(
			task_state_.task_name,
			task_state_.samples,
			task_state_.accuracy_report,
			TaskStateToJson(task_state_),
			parent_directory,
			QDateTime::currentDateTimeUtc(),
			&summary);

	if (!result.ok) {
		QMessageBox::critical(
			this,
			tr("成果包导出失败"),
			tr("无法在以下目录创建成果包：\n%1\n\n原因：%2")
			.arg(
				QDir::toNativeSeparators(
					parent_directory),
				result.message));
		AppendLog(
			tr("[成果包][错误] 导出失败；目录=%1；原因=%2")
			.arg(
				QDir::toNativeSeparators(
					parent_directory),
				result.message));
		statusBar()->showMessage(
			tr("成果包导出失败"),
			5000);
		return;
	}

	const QString output_directory =
		QDir::toNativeSeparators(
			summary.output_directory);
	const QString sampling_path =
		QDir::toNativeSeparators(
			summary.sampling_points_path);
	const QString interpretation_path =
		QDir::toNativeSeparators(
			summary.interpretation_results_path);
	const QString accuracy_path =
		QDir::toNativeSeparators(
			summary.accuracy_report_path);
	const QString project_path =
		QDir::toNativeSeparators(
			summary.project_path);

	AppendLog(
		tr("[成果包] 导出成功；目录=%1；抽样点=%2；解译结果=%3；"
			"精度报告=%4；工程=%5；总样本=%6；已解译=%7；Pending=%8")
		.arg(output_directory)
		.arg(sampling_path)
		.arg(interpretation_path)
		.arg(accuracy_path)
		.arg(project_path)
		.arg(summary.total_samples)
		.arg(summary.interpreted_samples)
		.arg(summary.pending_samples));

	QMessageBox::information(
		this,
		tr("成果包导出完成"),
		tr("成果包目录：%1\n\n"
			"抽样点：%2\n"
			"解译结果：%3\n"
			"精度报告：%4\n"
			"工程文件：%5\n\n"
			"总样本：%6　已解译：%7　Pending：%8")
		.arg(output_directory)
		.arg(sampling_path)
		.arg(interpretation_path)
		.arg(accuracy_path)
		.arg(project_path)
		.arg(summary.total_samples)
		.arg(summary.interpreted_samples)
		.arg(summary.pending_samples));

	statusBar()->showMessage(
		tr("成果包导出成功"),
		8000);
}
sampling::OperationResult
RemoteSamplingValidator::
RequestAccuracyReportFromStudentB(
	const QVector<sampling::Sample>& samples,
	sampling::AccuracyReport* report) const {
	if (report == nullptr) {
		return sampling::OperationResult::Fail(
			tr("精度报告输出指针为空。"));
	}

	if (samples.isEmpty()) {
		return sampling::OperationResult::Fail(
			tr("当前没有可用于精度评价的样本。"));
	}

	for (const sampling::Sample& sample : samples) {
		if (!IsSampleEligibleForAccuracy(sample)) {
			return sampling::OperationResult::Fail(
				tr("A 内部过滤错误：传给 B 的样本中"
					"仍包含不符合精度规则的记录。"));
		}
	}

	return sampling::AccuracyCalculator::Calculate(
		samples,
		report);
}