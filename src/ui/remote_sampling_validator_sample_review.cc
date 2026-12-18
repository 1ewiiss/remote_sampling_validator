#include "src/ui/remote_sampling_validator.h"
#include "src/ui/remote_sampling_validator_internal.h"
#include "src/ui/map_canvas.h"
#include "src/ui/ui_theme.h"
#include "src/core/quality_evaluator.h"
#include "src/core/raster_reader.h"

#include <algorithm>
#include <limits>
#include <utility>

#include <QtGui/QIcon>
#include <QtGui/QIntValidator>
#include <QtGui/QKeySequence>
#include <QtGui/QFontMetrics>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVector>
#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QWidget>
#include <QtWidgets/QAction>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QFrame>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStyle>
#include <QtWidgets/QSizePolicy>

using remote_sampling_validator_internal::FormatLocalDateTime;
using remote_sampling_validator_internal::FormatNumber;
using remote_sampling_validator_internal::IsSampleEligibleForAccuracy;
using remote_sampling_validator_internal::kQualityLocationBoundaryOrMixed;
using remote_sampling_validator_internal::kQualityLocationOrdinary;
using remote_sampling_validator_internal::kQualityLocationPure;

namespace {

	QIcon ReviewStatusIcon(
		QStyle* widget_style,
		sampling::ReviewStatus status) {
		if (widget_style == nullptr) {
			return QIcon();
		}

		QStyle::StandardPixmap pixmap =
			QStyle::SP_MessageBoxInformation;

		switch (status) {
		case sampling::ReviewStatus::kAccepted:
			pixmap = QStyle::SP_DialogApplyButton;
			break;
		case sampling::ReviewStatus::kRejected:
			pixmap = QStyle::SP_DialogCancelButton;
			break;
		case sampling::ReviewStatus::kUncertain:
			pixmap = QStyle::SP_MessageBoxWarning;
			break;
		case sampling::ReviewStatus::kPending:
			break;
		}

		return widget_style->standardIcon(pixmap);
	}

	QIcon QualityLevelIcon(
		QStyle* widget_style,
		sampling::QualityLevel level) {
		if (widget_style == nullptr) {
			return QIcon();
		}

		QStyle::StandardPixmap pixmap =
			QStyle::SP_MessageBoxInformation;

		switch (level) {
		case sampling::QualityLevel::kA:
		case sampling::QualityLevel::kB:
			pixmap = QStyle::SP_DialogApplyButton;
			break;
		case sampling::QualityLevel::kC:
			break;
		case sampling::QualityLevel::kD:
			pixmap = QStyle::SP_MessageBoxWarning;
			break;
		case sampling::QualityLevel::kE:
			pixmap = QStyle::SP_MessageBoxCritical;
			break;
		}

		return widget_style->standardIcon(pixmap);
	}

	QString SamplingMethodDisplayText(
		sampling::SamplingMethod method) {
		switch (method) {
		case sampling::SamplingMethod::kSimpleRandom:
			return QCoreApplication::translate(
				"RemoteSamplingValidator",
				"简单随机抽样");
		case sampling::SamplingMethod::kSystematic:
			return QCoreApplication::translate(
				"RemoteSamplingValidator",
				"系统抽样");
		case sampling::SamplingMethod::kStratified:
			return QCoreApplication::translate(
				"RemoteSamplingValidator",
				"分层抽样");
		case sampling::SamplingMethod::kCluster:
			return QCoreApplication::translate(
				"RemoteSamplingValidator",
				"整群抽样");
		case sampling::SamplingMethod::kUnknown:
			break;
		}

		return QCoreApplication::translate(
			"RemoteSamplingValidator",
			"未知");
	}

	QString ReviewStatusDisplayText(
		sampling::ReviewStatus status) {
		switch (status) {
		case sampling::ReviewStatus::kAccepted:
			return QCoreApplication::translate(
				"RemoteSamplingValidator",
				"已接受");
		case sampling::ReviewStatus::kRejected:
			return QCoreApplication::translate(
				"RemoteSamplingValidator",
				"已拒绝");
		case sampling::ReviewStatus::kUncertain:
			return QCoreApplication::translate(
				"RemoteSamplingValidator",
				"不确定");
		case sampling::ReviewStatus::kPending:
			break;
		}

		return QCoreApplication::translate(
			"RemoteSamplingValidator",
			"待确认");
	}

	void ConfigureReviewFormLayout(
		QFormLayout* form_layout) {
		if (form_layout == nullptr) {
			return;
		}

		form_layout->setContentsMargins(0, 0, 0, 0);
		form_layout->setHorizontalSpacing(16);
		form_layout->setVerticalSpacing(10);
		form_layout->setFieldGrowthPolicy(
			QFormLayout::AllNonFixedFieldsGrow);
		form_layout->setRowWrapPolicy(
			QFormLayout::WrapLongRows);
		form_layout->setLabelAlignment(
			Qt::AlignLeft | Qt::AlignVCenter);
	}

}  // namespace

void RemoteSamplingValidator::
RefreshSampleTable() {
	if (sample_table_widget_ == nullptr) {
		return;
	}

	QSignalBlocker blocker(
		sample_table_widget_);

	sample_table_widget_->clearContents();
	sample_table_widget_->setRowCount(
		task_state_.samples.size());

	for (int sample_index = 0;
		sample_index < task_state_.samples.size();
		++sample_index) {
		const sampling::Sample& sample =
			task_state_.samples.at(
				sample_index);

		const auto set_item =
			[this, sample_index](
				int column,
				const QString& text) -> QTableWidgetItem* {
					auto* item =
						new QTableWidgetItem(text);

					item->setData(
						Qt::UserRole,
						sample_index);

					sample_table_widget_->setItem(
						sample_index,
						column,
						item);

					return item;
			};

		auto* id_item =
			set_item(
				0,
				QString::number(sample.sample_id));

		id_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);

		auto* x_item =
			set_item(
				1,
				FormatNumber(sample.x));

		x_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);
		x_item->setToolTip(
			FormatNumber(sample.x));

		auto* y_item =
			set_item(
				2,
				FormatNumber(sample.y));

		y_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);
		y_item->setToolTip(
			FormatNumber(sample.y));

		auto* sampling_method_item =
			set_item(
				3,
				SamplingMethodDisplayText(
					sample.sampling_method));

		sampling_method_item->setToolTip(
			sampling_method_item->text());

		auto* stratum_id_item =
			set_item(
				4,
				sample.stratum_id.isEmpty()
				? tr("-")
				: sample.stratum_id);

		stratum_id_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);

		auto* cluster_id_item =
			set_item(
				5,
				sample.cluster_id.isEmpty()
				? tr("-")
				: sample.cluster_id);

		cluster_id_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);

		stratum_id_item->setToolTip(
			stratum_id_item->text());

		cluster_id_item->setToolTip(
			cluster_id_item->text());

		auto* classified_label_item =
			set_item(
				6,
				sample.classified_label >= 0
				? QString::number(
					sample.classified_label)
				: tr("未取值"));

		classified_label_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);

		auto* ground_truth_label_item =
			set_item(
				7,
				sample.ground_truth_label >= 0
				? QString::number(
					sample.ground_truth_label)
				: tr("未填写"));

		ground_truth_label_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);

		auto* status_item =
			set_item(
				8,
				ReviewStatusDisplayText(
					sample.review_status));

		status_item->setIcon(
			ReviewStatusIcon(
				sample_table_widget_->style(),
				sample.review_status));

		auto* quality_item =
			set_item(
				9,
				sampling::QualityLevelToString(
					sample.quality_level));

		quality_item->setIcon(
			QualityLevelIcon(
				sample_table_widget_->style(),
				sample.quality_level));
	}

	if (selected_sample_index_ >= 0 &&
		selected_sample_index_ <
		task_state_.samples.size()) {
		sample_table_widget_->selectRow(
			selected_sample_index_);
	}
	else {
		sample_table_widget_->clearSelection();
	}
}

void RemoteSamplingValidator::
RefreshSampleStatistics() {
	if (sample_statistics_label_ == nullptr) {
		return;
	}

	int confirmed_count = 0;
	int accuracy_eligible_count = 0;

	for (const sampling::Sample& sample :
		task_state_.samples) {
		if (sample.review_status !=
			sampling::ReviewStatus::kPending) {
			++confirmed_count;
		}

		if (IsSampleEligibleForAccuracy(sample)) {
			++accuracy_eligible_count;
		}
	}

	const int total_count =
		task_state_.samples.size();

	const int pending_count =
		total_count - confirmed_count;

	sample_statistics_label_->setText(
		tr("样本总数：%1　已确认：%2　"
			"精度有效：%3　待确认：%4")
		.arg(total_count)
		.arg(confirmed_count)
		.arg(accuracy_eligible_count)
		.arg(pending_count));
}

void RemoteSamplingValidator::
RefreshReviewHistoryTable() {
	if (review_history_table_widget_ ==
		nullptr) {
		return;
	}

	QSignalBlocker blocker(
		review_history_table_widget_);

	review_history_table_widget_->
		setSortingEnabled(false);

	review_history_table_widget_->
		clearContents();

	QVector<sampling::ReviewRecord> ordered_records =
		task_state_.review_records;

	std::stable_sort(
		ordered_records.begin(),
		ordered_records.end(),
		[](const sampling::ReviewRecord& left,
			const sampling::ReviewRecord& right) {
				return left.review_time <
					right.review_time;
		});

	review_history_table_widget_->
		setRowCount(
			ordered_records.size());

	for (int row = 0;
		row < ordered_records.size();
		++row) {
		const sampling::ReviewRecord& record =
			ordered_records.at(row);

		const auto set_item =
			[this, row](
				int column,
				const QString& text) -> QTableWidgetItem* {
					auto* item =
						new QTableWidgetItem(text);

					review_history_table_widget_->
						setItem(
							row,
							column,
							item);

					return item;
			};

		auto* sample_id_item =
			set_item(
				0,
				QString::number(
					record.sample_id));

		sample_id_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);

		auto* old_label_item =
			set_item(
				1,
				record.old_label >= 0
				? QString::number(
					record.old_label)
				: tr("-"));

		old_label_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);

		auto* new_label_item =
			set_item(
				2,
				record.new_label >= 0
				? QString::number(
					record.new_label)
				: tr("-"));

		new_label_item->setTextAlignment(
			Qt::AlignRight | Qt::AlignVCenter);

		auto* status_item =
			set_item(
				3,
				ReviewStatusDisplayText(
					record.review_status));

		status_item->setIcon(
			ReviewStatusIcon(
				review_history_table_widget_->style(),
				record.review_status));

		auto* quality_item =
			set_item(
				4,
				sampling::QualityLevelToString(
					record.quality_level));

		quality_item->setIcon(
			QualityLevelIcon(
				review_history_table_widget_->style(),
				record.quality_level));

		set_item(
			5,
			record.reviewer.isEmpty()
			? tr("-")
			: record.reviewer);

		set_item(
			6,
			FormatLocalDateTime(
				record.review_time,
				tr("-")));

		const QString note_text =
			record.note.isEmpty()
			? tr("-")
			: record.note;

		auto* note_item =
			set_item(
				7,
				note_text);

		note_item->setToolTip(
			note_text);
	}

	if (toggle_review_history_button_ != nullptr) {
		const int history_count =
			ordered_records.size();

		if (history_count == 0) {
			QSignalBlocker toggle_blocker(
				toggle_review_history_button_);

			toggle_review_history_button_->
				setChecked(false);

			review_history_table_widget_->
				setVisible(false);
		}

		toggle_review_history_button_->setEnabled(
			history_count > 0);

		toggle_review_history_button_->setText(
			toggle_review_history_button_->
			isChecked()
			? tr("收起确认历史（%1）")
			.arg(history_count)
			: tr("展开确认历史（%1）")
			.arg(history_count));
	}

	review_history_table_widget_->
		resizeRowsToContents();
}

void RemoteSamplingValidator::
RefreshSampleViews() {
	if (export_sample_points_action_ != nullptr) {
		export_sample_points_action_->setEnabled(
			!task_state_.samples.isEmpty());
	}

	if (map_canvas_ == nullptr) {
		return;
	}

	QString display_warning;

	map_canvas_->SetSamplePoints(
		task_state_.samples,
		&display_warning);

	if (!display_warning.isEmpty()) {
		AppendLog(
			tr("[样本][警告] %1")
			.arg(display_warning));
	}

	UpdateSampleLayerNode();
	RefreshSampleTable();
	RefreshSampleStatistics();
	RefreshReviewHistoryTable();

	map_canvas_->SetLayerVisible(
		MapLayerType::kSamplePoints,
		task_state_.sample_layer_visible);

	if (task_state_.samples.isEmpty()) {
		ClearSelectedSample();
		return;
	}

	if (selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size()) {
		selected_sample_index_ = 0;
	}

	map_canvas_->SelectSample(
		selected_sample_index_);

	RefreshSampleTable();
	LoadSelectedSampleIntoForm();
}

bool RemoteSamplingValidator::
SelectSampleIndex(
	int sample_index) {
	if (sample_index < 0 ||
		sample_index >=
		task_state_.samples.size()) {
		return false;
	}

	// 只有真正切换到另一条样本时，
	// 才需要处理当前表单未保存内容。
	if (sample_index != selected_sample_index_ &&
		!MaybeResolveUnsavedReview()) {
		return false;
	}

	selected_sample_index_ =
		sample_index;

	if (sample_table_widget_ != nullptr) {
		is_syncing_sample_selection_ = true;

		{
			QSignalBlocker blocker(
				sample_table_widget_);

			sample_table_widget_->selectRow(
				sample_index);

			QTableWidgetItem* const selected_item =
				sample_table_widget_->item(
					sample_index,
					0);

			if (selected_item != nullptr) {
				sample_table_widget_->scrollToItem(
					selected_item,
					QAbstractItemView::EnsureVisible);
			}
		}

		is_syncing_sample_selection_ = false;
	}

	if (map_canvas_ != nullptr) {
		map_canvas_->SelectSample(
			sample_index);
	}

	LoadSelectedSampleIntoForm();
	return true;
}

void RemoteSamplingValidator::
HandleMapSampleSelected(
	int sample_index) {
	const int previous_sample_index =
		selected_sample_index_;

	if (!SelectSampleIndex(sample_index)) {
		// 用户选择“取消”时，
		// MapCanvas 已经临时高亮了新点，
		// 所以必须恢复旧高亮。
		if (map_canvas_ != nullptr) {
			map_canvas_->SelectSample(
				previous_sample_index);
		}

		return;
	}

	if (sample_confirmation_page_index_ >= 0 &&
		task_tab_widget_ != nullptr) {
		task_tab_widget_->setCurrentIndex(
			sample_confirmation_page_index_);
	}
}

void RemoteSamplingValidator::
HandleSampleTableSelectionChanged() {
	if (is_syncing_sample_selection_ ||
		sample_table_widget_ == nullptr) {
		return;
	}

	const int current_row =
		sample_table_widget_->currentRow();

	if (current_row < 0) {
		return;
	}

	QTableWidgetItem* id_item =
		sample_table_widget_->item(
			current_row,
			0);

	if (id_item == nullptr) {
		return;
	}

	// RefreshSampleTable() 已经把 sample_index
	// 放进每个单元格的 Qt::UserRole。
	const int requested_sample_index =
		id_item->data(
			Qt::UserRole).toInt();

	const int previous_sample_index =
		selected_sample_index_;

	if (SelectSampleIndex(
		requested_sample_index)) {
		return;
	}

	// 用户取消切换，恢复旧表格行。
	is_syncing_sample_selection_ = true;

	{
		QSignalBlocker blocker(
			sample_table_widget_);

		if (previous_sample_index >= 0 &&
			previous_sample_index <
			task_state_.samples.size()) {
			sample_table_widget_->selectRow(
				previous_sample_index);
		}
		else {
			sample_table_widget_->
				clearSelection();
		}
	}

	is_syncing_sample_selection_ = false;
}

void RemoteSamplingValidator::
HandlePreviousSample() {
	if (selected_sample_index_ <= 0) {
		return;
	}

	SelectSampleIndex(
		selected_sample_index_ - 1);
}

void RemoteSamplingValidator::
HandleNextSample() {
	if (selected_sample_index_ < 0 ||
		selected_sample_index_ + 1 >=
		task_state_.samples.size()) {
		return;
	}

	SelectSampleIndex(
		selected_sample_index_ + 1);
}

sampling::QualityFactors
RemoteSamplingValidator::
BuildQualityFactorsFromForm() const {
	sampling::QualityFactors factors;

	factors.is_very_confident =
		confidence_combo_box_ != nullptr &&
		confidence_combo_box_->
		currentData().toBool();

	factors.has_clear_imagery =
		image_condition_combo_box_ != nullptr &&
		image_condition_combo_box_->
		currentData().toBool();

	const int location_condition =
		location_condition_combo_box_ != nullptr
		? location_condition_combo_box_->
		currentData().toInt()
		: kQualityLocationOrdinary;

	factors.is_pure_location =
		location_condition ==
		kQualityLocationPure;

	factors.has_boundary_or_mixed_pixel =
		location_condition ==
		kQualityLocationBoundaryOrMixed;

	factors.has_consistent_evidence =
		consistent_evidence_check_box_ != nullptr &&
		consistent_evidence_check_box_->
		isChecked();

	factors.has_severe_issue =
		severe_issue_check_box_ != nullptr &&
		severe_issue_check_box_->
		isChecked();

	// 普通备注不能自动判定为严重问题。
	// 严重问题由专门的复选框控制。
	factors.has_invalidating_note = false;

	return factors;
}

void RemoteSamplingValidator::
HandleCalculateQuality() {
	if (is_loading_review_form_ ||
		selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size() ||
		quality_score_label_ == nullptr ||
		quality_level_combo_box_ == nullptr) {
		return;
	}

	const sampling::QualityAssessment assessment =
		sampling::QualityEvaluator::Evaluate(
			BuildQualityFactorsFromForm());

	quality_score_label_->setText(
		QString::number(
			assessment.quality_score));

	const int quality_index =
		quality_level_combo_box_->findData(
			static_cast<int>(
				assessment.quality_level));

	if (quality_index >= 0) {
		QSignalBlocker blocker(
			quality_level_combo_box_);

		quality_level_combo_box_->
			setCurrentIndex(
				quality_index);
	}

	MarkReviewFormDirty();
}

void RemoteSamplingValidator::
LoadSelectedSampleIntoForm() {
	if (selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size()) {
		ClearSelectedSample();
		return;
	}

	is_loading_review_form_ = true;

	sampling::Sample& sample =
		task_state_.samples[
			selected_sample_index_];

	ClearReviewValidationFeedback();

	if (sample_review_stack_ != nullptr &&
		sample_review_editor_widget_ != nullptr) {
		sample_review_stack_->setCurrentWidget(
			sample_review_editor_widget_);
	}

	if (selected_sample_context_label_ != nullptr) {
		selected_sample_context_label_->setText(
			tr("当前审核：样本 %1（第 %2 / %3 条）")
			.arg(sample.sample_id)
			.arg(selected_sample_index_ + 1)
			.arg(task_state_.samples.size()));
	}

	selected_sample_id_label_->setText(
		QString::number(
			sample.sample_id));

	selected_coordinate_label_->setText(
		tr("X=%1，Y=%2")
		.arg(FormatNumber(sample.x))
		.arg(FormatNumber(sample.y)));

	selected_method_label_->setText(
		SamplingMethodDisplayText(
			sample.sampling_method));

	sample_value_error_label_->clear();
	UiTheme::SetFeedbackState(
		sample_value_error_label_,
		UiTheme::FeedbackState::kNone);

	// classified_label == -1 表示还没有有效分类值。
	// 打开旧工程的恢复阶段暂时不自动取值，
	// 避免恢复过程产生额外脏状态。
	if (sample.classified_label < 0 &&
		!is_restoring_state_) {
		if (raster_reader_ == nullptr ||
			!raster_reader_->IsOpen()) {
			const QString error_message =
				tr("无法取得原分类值：分类图未打开。");

			sample_value_error_label_->setText(
				error_message);
			UiTheme::SetFeedbackState(
				sample_value_error_label_,
				UiTheme::FeedbackState::kError);

			AppendLog(
				tr("[样本][错误] sample_id=%1：%2")
				.arg(sample.sample_id)
				.arg(error_message));
		}
		else {
			int classified_label = -1;

			const sampling::OperationResult result =
				raster_reader_->GetValue(
					sample.x,
					sample.y,
					&classified_label);

			if (result.ok) {
				sample.classified_label =
					classified_label;

				InvalidateAccuracyReport(
					tr("样本分类值已变化，"
						"请重新生成精度报告。"));

				MarkDirty();

				AppendLog(
					tr("[样本] sample_id=%1："
						"从分类图取得原分类值 %2。")
					.arg(sample.sample_id)
					.arg(classified_label));

				// classified_label 变化后，
				// 立即更新表格的“原分类”列。
				RefreshSampleTable();
			}
			else {
				const QString error_message =
					tr("原分类取值失败：%1")
					.arg(result.message);

				sample_value_error_label_->setText(
					error_message);
				UiTheme::SetFeedbackState(
					sample_value_error_label_,
					UiTheme::FeedbackState::kError);
				AppendLog(
					tr("[样本][错误] sample_id=%1，"
						"坐标（%2，%3）取值失败：%4")
					.arg(sample.sample_id)
					.arg(FormatNumber(sample.x))
					.arg(FormatNumber(sample.y))
					.arg(result.message));

				// 失败时不要修改 classified_label。
				// 它继续保持 -1，不能填 0 或其他假值。
			}
		}
	}

	selected_classified_label_->setText(
		sample.classified_label >= 0
		? QString::number(
			sample.classified_label)
		: tr("未取得有效值"));

	ground_truth_label_line_edit_->setText(
		sample.ground_truth_label >= 0
		? QString::number(
			sample.ground_truth_label)
		: QString());

	const int status_index =
		review_status_combo_box_->findData(
			static_cast<int>(
				sample.review_status));

	review_status_combo_box_->setCurrentIndex(
		status_index >= 0
		? status_index
		: 0);
	const int confidence_index =
		confidence_combo_box_->findData(
			sample.is_very_confident);

	confidence_combo_box_->setCurrentIndex(
		confidence_index >= 0
		? confidence_index
		: 0);

	const int image_condition_index =
		image_condition_combo_box_->findData(
			sample.has_clear_imagery);

	image_condition_combo_box_->setCurrentIndex(
		image_condition_index >= 0
		? image_condition_index
		: 0);

	int location_condition =
		kQualityLocationOrdinary;

	if (sample.is_pure_location) {
		location_condition =
			kQualityLocationPure;
	}
	else if (
		sample.has_boundary_or_mixed_pixel) {
		location_condition =
			kQualityLocationBoundaryOrMixed;
	}

	const int location_condition_index =
		location_condition_combo_box_->findData(
			location_condition);

	location_condition_combo_box_->
		setCurrentIndex(
			location_condition_index >= 0
			? location_condition_index
			: 0);

	consistent_evidence_check_box_->
		setChecked(
			sample.has_consistent_evidence);

	severe_issue_check_box_->setChecked(
		sample.has_severe_issue);

	quality_score_label_->setText(
		QString::number(
			sample.quality_score));
	const int quality_index =
		quality_level_combo_box_->findData(
			static_cast<int>(
				sample.quality_level));

	quality_level_combo_box_->setCurrentIndex(
		quality_index >= 0
		? quality_index
		: quality_level_combo_box_->findData(
			static_cast<int>(
				sampling::QualityLevel::kC)));

	review_note_text_edit_->setPlainText(
		sample.note);

	// reviewer 不在 Sample 中，
	// 从该样本最后一条 ReviewRecord 回显。
	QString last_reviewer;

	for (int record_index =
		task_state_.review_records.size() - 1;
		record_index >= 0;
		--record_index) {
		const sampling::ReviewRecord& record =
			task_state_.review_records.at(
				record_index);

		if (record.sample_id ==
			sample.sample_id) {
			last_reviewer =
				record.reviewer;
			break;
		}
	}

	reviewer_line_edit_->setText(
		last_reviewer);

	ground_truth_label_line_edit_->
		setEnabled(true);

	review_status_combo_box_->
		setEnabled(true);

	quality_score_label_->setEnabled(true);
	confidence_combo_box_->setEnabled(true);
	image_condition_combo_box_->setEnabled(true);
	location_condition_combo_box_->setEnabled(true);

	consistent_evidence_check_box_->
		setEnabled(true);

	severe_issue_check_box_->
		setEnabled(true);

	calculate_quality_button_->
		setEnabled(true);

	quality_level_combo_box_->
		setEnabled(true);

	reviewer_line_edit_->setEnabled(true);
	review_note_text_edit_->setEnabled(true);
	save_review_button_->setEnabled(true);

	previous_sample_button_->setEnabled(
		selected_sample_index_ > 0);

	next_sample_button_->setEnabled(
		selected_sample_index_ + 1 <
		task_state_.samples.size());

	is_loading_review_form_ = false;
	review_form_dirty_ = false;
}

void RemoteSamplingValidator::
ClearSelectedSample() {
	selected_sample_index_ = -1;
	review_form_dirty_ = false;
	is_loading_review_form_ = true;

	if (sample_table_widget_ != nullptr) {
		QSignalBlocker blocker(
			sample_table_widget_);

		sample_table_widget_->
			clearSelection();
	}

	if (map_canvas_ != nullptr) {
		map_canvas_->SelectSample(-1);
	}

	ClearReviewValidationFeedback();

	if (sample_review_stack_ != nullptr &&
		sample_review_empty_state_label_ != nullptr) {
		const bool has_samples =
			!task_state_.samples.isEmpty();

		sample_review_empty_state_label_->setText(
			has_samples
			? tr("尚未选择样本。\n"
				"请在上方样本表中选择一条记录，"
				"地图将同步定位到该样本。")
			: tr("当前没有可审核样本。\n"
				"请先在“抽样设计”中生成样本，"
				"或导入样本点。"));

		sample_review_stack_->setCurrentWidget(
			sample_review_empty_state_label_);
	}

	if (selected_sample_context_label_ != nullptr) {
		selected_sample_context_label_->setText(
			task_state_.samples.isEmpty()
			? tr("当前没有可审核样本")
			: tr("当前未选择样本"));
	}

	if (selected_sample_id_label_ != nullptr) {
		selected_sample_id_label_->setText(
			tr("未选择"));

		selected_coordinate_label_->setText(
			tr("-"));

		selected_method_label_->setText(
			tr("-"));

		selected_classified_label_->setText(
			tr("-"));
	}

	if (sample_value_error_label_ != nullptr) {
		sample_value_error_label_->clear();
		UiTheme::SetFeedbackState(
			sample_value_error_label_,
			UiTheme::FeedbackState::kNone);
	}

	if (ground_truth_label_line_edit_ != nullptr) {
		ground_truth_label_line_edit_->clear();
		ground_truth_label_line_edit_->
			setEnabled(false);
	}

	if (review_status_combo_box_ != nullptr) {
		review_status_combo_box_->
			setCurrentIndex(0);

		review_status_combo_box_->
			setEnabled(false);
	}
	if (quality_score_label_ != nullptr) {
		quality_score_label_->setText(
			tr("-"));

		quality_score_label_->setEnabled(
			false);
	}

	if (confidence_combo_box_ != nullptr) {
		confidence_combo_box_->
			setCurrentIndex(0);

		confidence_combo_box_->
			setEnabled(false);
	}

	if (image_condition_combo_box_ != nullptr) {
		image_condition_combo_box_->
			setCurrentIndex(0);

		image_condition_combo_box_->
			setEnabled(false);
	}

	if (location_condition_combo_box_ != nullptr) {
		const int ordinary_index =
			location_condition_combo_box_->
			findData(
				kQualityLocationOrdinary);

		location_condition_combo_box_->
			setCurrentIndex(
				ordinary_index >= 0
				? ordinary_index
				: 0);

		location_condition_combo_box_->
			setEnabled(false);
	}

	if (consistent_evidence_check_box_ !=
		nullptr) {
		consistent_evidence_check_box_->
			setChecked(false);

		consistent_evidence_check_box_->
			setEnabled(false);
	}

	if (severe_issue_check_box_ != nullptr) {
		severe_issue_check_box_->
			setChecked(false);

		severe_issue_check_box_->
			setEnabled(false);
	}

	if (calculate_quality_button_ != nullptr) {
		calculate_quality_button_->
			setEnabled(false);
	}
	if (quality_level_combo_box_ != nullptr) {
		const int default_quality_index =
			quality_level_combo_box_->findData(
				static_cast<int>(
					sampling::QualityLevel::kC));

		quality_level_combo_box_->setCurrentIndex(
			default_quality_index);

		quality_level_combo_box_->
			setEnabled(false);
	}

	if (reviewer_line_edit_ != nullptr) {
		reviewer_line_edit_->clear();
		reviewer_line_edit_->setEnabled(false);
	}

	if (review_note_text_edit_ != nullptr) {
		review_note_text_edit_->clear();
		review_note_text_edit_->setEnabled(false);
	}

	if (previous_sample_button_ != nullptr) {
		previous_sample_button_->setEnabled(false);
	}

	if (next_sample_button_ != nullptr) {
		next_sample_button_->setEnabled(false);
	}

	if (save_review_button_ != nullptr) {
		save_review_button_->setEnabled(false);
	}

	is_loading_review_form_ = false;
}

void RemoteSamplingValidator::
ClearReviewSaveFeedback() {
	if (review_save_error_label_ == nullptr) {
		return;
	}

	review_save_error_label_->clear();
	review_save_error_label_->setVisible(false);

	UiTheme::SetFeedbackState(
		review_save_error_label_,
		UiTheme::FeedbackState::kNone);
}

void RemoteSamplingValidator::
ClearReviewValidationFeedback() {
	if (ground_truth_label_error_label_ !=
		nullptr) {
		ground_truth_label_error_label_->clear();
		ground_truth_label_error_label_->setVisible(false);

		UiTheme::SetFeedbackState(
			ground_truth_label_error_label_,
			UiTheme::FeedbackState::kNone);
	}

	if (ground_truth_label_line_edit_ != nullptr) {
		UiTheme::SetFeedbackState(
			ground_truth_label_line_edit_,
			UiTheme::FeedbackState::kNone);

		ground_truth_label_line_edit_->
			setAccessibleDescription(
				QString());
	}

	ClearReviewSaveFeedback();
}

void RemoteSamplingValidator::
MarkReviewFormDirty() {
	if (is_loading_review_form_ ||
		selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size()) {
		return;
	}

	review_form_dirty_ = true;

	if (selected_sample_context_label_ != nullptr) {
		const sampling::Sample& sample =
			task_state_.samples.at(
				selected_sample_index_);

		selected_sample_context_label_->setText(
			tr("当前审核：样本 %1（第 %2 / %3 条）— 有未保存修改")
			.arg(sample.sample_id)
			.arg(selected_sample_index_ + 1)
			.arg(task_state_.samples.size()));
	}
}

bool RemoteSamplingValidator::
MaybeResolveUnsavedReview() {
	if (!review_form_dirty_) {
		return true;
	}

	const QMessageBox::StandardButton choice =
		QMessageBox::warning(
			this,
			tr("确认内容尚未保存"),
			tr("当前样本的确认内容尚未保存。\n"
				"是否先保存？"),
			QMessageBox::Save |
			QMessageBox::Discard |
			QMessageBox::Cancel,
			QMessageBox::Save);

	if (choice == QMessageBox::Save) {
		return SaveCurrentReview();
	}

	if (choice == QMessageBox::Discard) {
		review_form_dirty_ = false;

		// 把界面恢复成 Sample 中真正保存的内容。
		LoadSelectedSampleIntoForm();

		return true;
	}

	return false;
}

bool RemoteSamplingValidator::
SaveCurrentReview() {
	if (selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size()) {
		return false;
	}

	ClearReviewValidationFeedback();

	const QString ground_truth_text =
		ground_truth_label_line_edit_->
		text().trimmed();

	bool label_ok = false;

	const int new_label =
		ground_truth_text.toInt(
			&label_ok);

	if (ground_truth_text.isEmpty() ||
		!label_ok ||
		new_label < 0 ||
		!ground_truth_label_line_edit_->
		hasAcceptableInput()) {
		const QString error_message =
			tr("人工类别无效：当前内容不能作为类别编号。"
				"请填写大于或等于 0 的整数。");

		if (ground_truth_label_error_label_ !=
			nullptr) {
			ground_truth_label_error_label_->setText(
				error_message);
			ground_truth_label_error_label_->setVisible(true);

			UiTheme::SetFeedbackState(
				ground_truth_label_error_label_,
				UiTheme::FeedbackState::kError);
		}

		UiTheme::SetFeedbackState(
			ground_truth_label_line_edit_,
			UiTheme::FeedbackState::kError);

		ground_truth_label_line_edit_->
			setFocus();

		ground_truth_label_line_edit_->
			selectAll();

		ground_truth_label_line_edit_->
			setAccessibleDescription(
				error_message);

		return false;
	}

	sampling::Sample& sample =
		task_state_.samples[
			selected_sample_index_];

	const int sample_id =
		sample.sample_id;

	const int old_label =
		sample.ground_truth_label;

	const auto review_status =
		static_cast<sampling::ReviewStatus>(
			review_status_combo_box_->
			currentData().toInt());

	const auto quality_level =
		static_cast<sampling::QualityLevel>(
			quality_level_combo_box_->
			currentData().toInt());

	const QString reviewer =
		reviewer_line_edit_->
		text().trimmed();

	const QString note =
		review_note_text_edit_->
		toPlainText().trimmed();

	const sampling::QualityFactors factors =
		BuildQualityFactorsFromForm();

	// 先修改副本。B 返回失败时，原 Sample 不受影响。
	sampling::Sample updated_sample =
		sample;

	updated_sample.ground_truth_label =
		new_label;

	updated_sample.review_status =
		review_status;

	updated_sample.note = note;

	updated_sample.is_very_confident =
		factors.is_very_confident;

	updated_sample.is_pure_location =
		factors.is_pure_location;

	updated_sample.has_clear_imagery =
		factors.has_clear_imagery;

	updated_sample.has_consistent_evidence =
		factors.has_consistent_evidence;

	updated_sample.has_boundary_or_mixed_pixel =
		factors.has_boundary_or_mixed_pixel;

	updated_sample.has_severe_issue =
		factors.has_severe_issue;

	sampling::QualityAssessment assessment;

	const sampling::OperationResult
		calculate_result =
		sampling::QualityEvaluator::Apply(
			factors,
			&updated_sample,
			&assessment);

	if (!calculate_result.ok) {
		const QString error_message =
			tr("质量评价失败：%1")
			.arg(calculate_result.message);

		if (review_save_error_label_ != nullptr) {
			review_save_error_label_->setText(
				tr("%1 当前输入仍然保留；"
					"请检查质量因素后重新保存。")
				.arg(error_message));

			review_save_error_label_->setVisible(true);

			UiTheme::SetFeedbackState(
				review_save_error_label_,
				UiTheme::FeedbackState::kError);
		}

		confidence_combo_box_->setFocus(
			Qt::OtherFocusReason);

		AppendLog(
			tr("[质量][错误] sample_id=%1；%2")
			.arg(sample_id)
			.arg(error_message));

		statusBar()->showMessage(
			tr("确认保存失败，请检查质量因素"),
			5000);

		return false;
	}

	// 自动计算分数后，再应用用户当前选择的等级。
	// 因此仍然保留人工指定等级的能力。
	const sampling::OperationResult
		manual_level_result =
		sampling::QualityEvaluator::
		SetManualLevel(
			quality_level,
			&updated_sample);

	if (!manual_level_result.ok) {
		const QString error_message =
			tr("设置人工质量等级失败：%1")
			.arg(manual_level_result.message);

		if (review_save_error_label_ != nullptr) {
			review_save_error_label_->setText(
				tr("%1 当前输入仍然保留；"
					"请重新选择 A–E 质量等级后保存。")
				.arg(error_message));

			review_save_error_label_->setVisible(true);

			UiTheme::SetFeedbackState(
				review_save_error_label_,
				UiTheme::FeedbackState::kError);
		}

		quality_level_combo_box_->setFocus(
			Qt::OtherFocusReason);

		AppendLog(
			tr("[质量][错误] sample_id=%1；%2")
			.arg(sample_id)
			.arg(error_message));

		statusBar()->showMessage(
			tr("确认保存失败，请重新选择质量等级"),
			5000);

		return false;
	}

	// 两个接口都成功后才提交，避免半成品状态。
	sample = std::move(updated_sample);

	// 追加历史，不能覆盖旧记录。
	sampling::ReviewRecord record;
	record.sample_id = sample_id;
	record.old_label = old_label;
	record.new_label = new_label;
	record.review_status = review_status;
	record.quality_level = quality_level;
	record.reviewer = reviewer;
	record.review_time =
		QDateTime::currentDateTimeUtc();
	record.note = note;

	task_state_.review_records.append(
		record);

	InvalidateAccuracyReport(
		tr("样本确认结果已变化，"
			"请重新生成精度报告。"));

	review_form_dirty_ = false;

	// Sample、ReviewRecord 和报告有效性都属于工程状态。
	MarkDirty();

	// 一次性刷新颜色、表格和统计。
	RefreshSampleViews();

	if (review_save_error_label_ != nullptr) {
		const QString feedback_message =
			tr("[保存成功] 样本 %1 的确认结果已保存。")
			.arg(sample_id);

		review_save_error_label_->setText(
			feedback_message);
		review_save_error_label_->setVisible(true);

		UiTheme::SetFeedbackState(
			review_save_error_label_,
			UiTheme::FeedbackState::kSuccess);

		QLabel* const feedback_label =
			review_save_error_label_;

		QTimer::singleShot(
			5000,
			feedback_label,
			[feedback_label, feedback_message]() {
				if (feedback_label->text() !=
					feedback_message) {
					return;
				}

				feedback_label->clear();
				feedback_label->setVisible(false);

				UiTheme::SetFeedbackState(
					feedback_label,
					UiTheme::FeedbackState::kNone);
			});
	}

	AppendLog(
		tr("[确认] sample_id=%1；"
			"旧类别=%2；新类别=%3；"
			"状态=%4；质量=%5；确认人=%6")
		.arg(sample_id)
		.arg(old_label)
		.arg(new_label)
		.arg(
			sampling::ReviewStatusToString(
				review_status))
		.arg(
			sampling::QualityLevelToString(
				quality_level))
		.arg(
			reviewer.isEmpty()
			? tr("未填写")
			: reviewer));

	statusBar()->showMessage(
		tr("样本 %1 的确认结果已保存")
		.arg(sample_id),
		5000);

	return true;
}

void RemoteSamplingValidator::
CreateSampleConfirmationPage() {
	auto* page =
		new QWidget(task_tab_widget_);

	page->setObjectName(
		"sample_confirmation_page");

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(
		12, 12, 12, 12);

	page_layout->setSpacing(8);

	auto* page_title_label =
		new QLabel(
			tr("样本确认"),
			page);

	UiTheme::SetTextRole(
		page_title_label,
		UiTheme::TextRole::kPageTitle);

	auto* page_description_label =
		new QLabel(
			tr("在样本表中选择记录后，"
				"地图将同步定位。"
				"填写人工类别和质量信息后保存确认。"),
			page);

	page_description_label->setWordWrap(true);

	UiTheme::SetTextRole(
		page_description_label,
		UiTheme::TextRole::kSecondary);

	page_layout->addWidget(
		page_title_label);

	page_layout->addWidget(
		page_description_label);

	sample_statistics_label_ =
		new QLabel(
			tr("样本总数：0　已确认：0　"
				"精度有效：0　待确认：0"),
			page);

	UiTheme::SetTextRole(
		sample_statistics_label_,
		UiTheme::TextRole::kSecondary);

	sample_table_widget_ =
		new QTableWidget(page);

	sample_table_widget_->setObjectName(
		"sample_table_widget");

	sample_table_widget_->setAccessibleName(
		tr("样本导航表"));

	sample_table_widget_->setAccessibleDescription(
		tr("使用上下方向键选择样本，地图将同步定位。"));

	sample_table_widget_->setColumnCount(10);

	sample_table_widget_->setHorizontalHeaderLabels(
		QStringList()
		<< tr("编号")
		<< tr("X")
		<< tr("Y")
		<< tr("抽样方法")
		<< tr("分层编号")
		<< tr("群编号")
		<< tr("原分类")
		<< tr("人工类别")
		<< tr("确认状态")
		<< tr("质量等级"));

	sample_table_widget_->setSelectionBehavior(
		QAbstractItemView::SelectRows);

	sample_table_widget_->setSelectionMode(
		QAbstractItemView::SingleSelection);

	sample_table_widget_->setEditTriggers(
		QAbstractItemView::NoEditTriggers);

	sample_table_widget_->setSortingEnabled(false);
	sample_table_widget_->setAlternatingRowColors(true);
	sample_table_widget_->setWordWrap(false);
	sample_table_widget_->setTextElideMode(
		Qt::ElideRight);

	sample_table_widget_->setHorizontalScrollMode(
		QAbstractItemView::ScrollPerPixel);
	sample_table_widget_->setVerticalScrollMode(
		QAbstractItemView::ScrollPerPixel);

	sample_table_widget_->setTabKeyNavigation(false);

	const int sample_row_height =
		std::max(
			32,
			sample_table_widget_->
			fontMetrics().lineSpacing() + 12);

	sample_table_widget_->verticalHeader()->
		setVisible(false);

	sample_table_widget_->verticalHeader()->
		setDefaultSectionSize(
			sample_row_height);

	const int visible_sample_row_count = 4;

	sample_table_widget_->setMinimumHeight(
		sample_table_widget_->
		horizontalHeader()->
		sizeHint().height() +
		sample_row_height *
		visible_sample_row_count +
		2);

	auto* sample_header =
		sample_table_widget_->horizontalHeader();

	sample_header->setStretchLastSection(false);
	sample_header->setMinimumSectionSize(56);

	// 编号。
	sample_header->setSectionResizeMode(
		0,
		QHeaderView::Fixed);
	sample_table_widget_->setColumnWidth(0, 64);

	// X、Y 坐标允许人工调整。
	sample_header->setSectionResizeMode(
		1,
		QHeaderView::Interactive);
	sample_table_widget_->setColumnWidth(1, 104);

	sample_header->setSectionResizeMode(
		2,
		QHeaderView::Interactive);
	sample_table_widget_->setColumnWidth(2, 104);

	// 抽样方法吸收剩余空间。
	sample_header->setSectionResizeMode(
		3,
		QHeaderView::Stretch);

	// 分层编号可能是字符串，允许用户调整。
	sample_header->setSectionResizeMode(
		4,
		QHeaderView::Interactive);
	sample_table_widget_->setColumnWidth(4, 96);

	// 群编号可能是字符串，允许用户调整。
	sample_header->setSectionResizeMode(
		5,
		QHeaderView::Interactive);
	sample_table_widget_->setColumnWidth(5, 88);

	// 原分类。
	sample_header->setSectionResizeMode(
		6,
		QHeaderView::Fixed);
	sample_table_widget_->setColumnWidth(6, 78);

	// 人工类别。
	sample_header->setSectionResizeMode(
		7,
		QHeaderView::Fixed);
	sample_table_widget_->setColumnWidth(7, 82);

	// 确认状态。
	sample_header->setSectionResizeMode(
		8,
		QHeaderView::Fixed);
	sample_table_widget_->setColumnWidth(8, 96);

	// 质量等级。
	sample_header->setSectionResizeMode(
		9,
		QHeaderView::Fixed);
	sample_table_widget_->setColumnWidth(9, 80);

	auto* details_group_box =
		new QGroupBox(
			tr("基础信息（只读）"),
			page);

	auto* details_layout =
		new QFormLayout(details_group_box);

	ConfigureReviewFormLayout(details_layout);

	selected_sample_id_label_ =
		new QLabel(tr("未选择"), details_group_box);

	selected_coordinate_label_ =
		new QLabel(tr("-"), details_group_box);

	selected_method_label_ =
		new QLabel(tr("-"), details_group_box);

	selected_classified_label_ =
		new QLabel(tr("-"), details_group_box);

	sample_value_error_label_ =
		new QLabel(details_group_box);

	sample_value_error_label_->setWordWrap(true);

	UiTheme::SetFeedbackState(
		sample_value_error_label_,
		UiTheme::FeedbackState::kNone);

	selected_sample_id_label_->
		setTextInteractionFlags(
			Qt::TextSelectableByMouse);

	selected_coordinate_label_->
		setTextInteractionFlags(
			Qt::TextSelectableByMouse);

	selected_method_label_->
		setTextInteractionFlags(
			Qt::TextSelectableByMouse);

	selected_classified_label_->
		setTextInteractionFlags(
			Qt::TextSelectableByMouse);

	details_layout->addRow(
		tr("编号："),
		selected_sample_id_label_);

	details_layout->addRow(
		tr("坐标："),
		selected_coordinate_label_);

	details_layout->addRow(
		tr("抽样方法："),
		selected_method_label_);

	details_layout->addRow(
		tr("原分类："),
		selected_classified_label_);

	details_layout->addRow(
		QString(),
		sample_value_error_label_);

	auto* classification_group_box =
		new QGroupBox(
			tr("人工类别"),
			page);

	auto* classification_layout =
		new QFormLayout(
			classification_group_box);

	auto* review_status_group_box =
		new QGroupBox(
			tr("确认状态"),
			page);

	auto* review_status_layout =
		new QFormLayout(
			review_status_group_box);

	ConfigureReviewFormLayout(
		classification_layout);

	ConfigureReviewFormLayout(
		review_status_layout);

	auto* quality_group_box =
		new QGroupBox(
			tr("质量因素与评价"),
			page);

	auto* quality_layout =
		new QFormLayout(
			quality_group_box);

	auto* reviewer_group_box =
		new QGroupBox(
			tr("审核人和备注"),
			page);

	auto* reviewer_layout =
		new QFormLayout(
			reviewer_group_box);

	ConfigureReviewFormLayout(
		quality_layout);

	ConfigureReviewFormLayout(
		reviewer_layout);

	ground_truth_label_line_edit_ =
		new QLineEdit(
			classification_group_box);

	ground_truth_label_line_edit_->setValidator(
		new QIntValidator(
			0,
			std::numeric_limits<int>::max(),
			ground_truth_label_line_edit_));

	ground_truth_label_error_label_ =
		new QLabel(
			classification_group_box);

	ground_truth_label_error_label_->setWordWrap(
		true);
	ground_truth_label_error_label_->setVisible(false);

	UiTheme::SetTextRole(
		ground_truth_label_error_label_,
		UiTheme::TextRole::kCaption);

	UiTheme::SetFeedbackState(
		ground_truth_label_error_label_,
		UiTheme::FeedbackState::kNone);

	review_status_combo_box_ =
		new QComboBox(
			review_status_group_box);

	review_status_combo_box_->addItem(
		ReviewStatusIcon(
			review_status_combo_box_->style(),
			sampling::ReviewStatus::kPending),
		ReviewStatusDisplayText(
			sampling::ReviewStatus::kPending),
		static_cast<int>(
			sampling::ReviewStatus::kPending));

	review_status_combo_box_->addItem(
		ReviewStatusIcon(
			review_status_combo_box_->style(),
			sampling::ReviewStatus::kAccepted),
		ReviewStatusDisplayText(
			sampling::ReviewStatus::kAccepted),
		static_cast<int>(
			sampling::ReviewStatus::kAccepted));

	review_status_combo_box_->addItem(
		ReviewStatusIcon(
			review_status_combo_box_->style(),
			sampling::ReviewStatus::kRejected),
		ReviewStatusDisplayText(
			sampling::ReviewStatus::kRejected),
		static_cast<int>(
			sampling::ReviewStatus::kRejected));

	review_status_combo_box_->addItem(
		ReviewStatusIcon(
			review_status_combo_box_->style(),
			sampling::ReviewStatus::kUncertain),
		ReviewStatusDisplayText(
			sampling::ReviewStatus::kUncertain),
		static_cast<int>(
			sampling::ReviewStatus::kUncertain));

	quality_score_label_ =
		new QLabel(
			tr("60"),
			quality_group_box);

	confidence_combo_box_ =
		new QComboBox(quality_group_box);

	confidence_combo_box_->addItem(
		tr("一般或未指定"),
		false);

	confidence_combo_box_->addItem(
		tr("非常确定（+20）"),
		true);

	image_condition_combo_box_ =
		new QComboBox(quality_group_box);

	image_condition_combo_box_->addItem(
		tr("一般或不清晰"),
		false);

	image_condition_combo_box_->addItem(
		tr("参考影像清晰（+10）"),
		true);

	location_condition_combo_box_ =
		new QComboBox(quality_group_box);

	location_condition_combo_box_->addItem(
		tr("普通位置"),
		kQualityLocationOrdinary);

	location_condition_combo_box_->addItem(
		tr("纯净地物内部（+10）"),
		kQualityLocationPure);

	location_condition_combo_box_->addItem(
		tr("边界或混合像元（-20）"),
		kQualityLocationBoundaryOrMixed);

	consistent_evidence_check_box_ =
		new QCheckBox(
			tr("多源证据一致（+10）"),
			quality_group_box);

	severe_issue_check_box_ =
		new QCheckBox(
			tr("严重问题或样本不可用（-30）"),
			quality_group_box);

	calculate_quality_button_ =
		new QPushButton(
			tr("自动计算质量"),
			quality_group_box);

	quality_level_combo_box_ =
		new QComboBox(quality_group_box);

	const QVector<sampling::QualityLevel>
		quality_levels = {
			sampling::QualityLevel::kA,
			sampling::QualityLevel::kB,
			sampling::QualityLevel::kC,
			sampling::QualityLevel::kD,
			sampling::QualityLevel::kE,
	};

	for (sampling::QualityLevel quality_level :
	quality_levels) {
		quality_level_combo_box_->addItem(
			QualityLevelIcon(
				quality_level_combo_box_->style(),
				quality_level),
			sampling::QualityLevelToString(
				quality_level),
			static_cast<int>(quality_level));
	}

	quality_level_help_label_ =
		new QLabel(
			tr(
				"A（90–100）：非常可靠，优先保留。\n"
				"B（75–89）：比较可靠，可正常使用。\n"
				"C（60–74）：一般可靠，建议复核。\n"
				"D（40–59）：不太可靠，不建议直接用于正式评价。\n"
				"E（0–39）：不可用，应从样本精度评估中排除。"),
			quality_group_box);

	quality_level_help_label_->setWordWrap(true);

	UiTheme::SetTextRole(
		quality_level_help_label_,
		UiTheme::TextRole::kSecondary);

	UiTheme::SetSurfaceRole(
		quality_level_help_label_,
		UiTheme::SurfaceRole::kAlternate);

	reviewer_line_edit_ =
		new QLineEdit(
			reviewer_group_box);

	review_note_text_edit_ =
		new QPlainTextEdit(
			reviewer_group_box);

	const int note_minimum_height =
		review_note_text_edit_->
		fontMetrics().lineSpacing() * 3 + 20;

	review_note_text_edit_->setMinimumHeight(
		note_minimum_height);
	review_note_text_edit_->setSizePolicy(
		QSizePolicy::Expanding,
		QSizePolicy::MinimumExpanding);

	review_note_text_edit_->setTabChangesFocus(true);

	auto* ground_truth_field =
		new QWidget(classification_group_box);

	auto* ground_truth_field_layout =
		new QVBoxLayout(ground_truth_field);

	ground_truth_field_layout->setContentsMargins(
		0, 0, 0, 0);
	ground_truth_field_layout->setSpacing(4);
	ground_truth_field_layout->addWidget(
		ground_truth_label_line_edit_);
	ground_truth_field_layout->addWidget(
		ground_truth_label_error_label_);

	auto* ground_truth_label =
		new QLabel(
			tr("人工类别："),
			classification_group_box);

	ground_truth_label->setBuddy(
		ground_truth_label_line_edit_);

	classification_layout->addRow(
		ground_truth_label,
		ground_truth_field);

	review_status_layout->addRow(
		tr("状态："),
		review_status_combo_box_);

	quality_layout->addRow(
		tr("质量分数（自动计算）："),
		quality_score_label_);

	quality_layout->addRow(
		tr("人工置信度："),
		confidence_combo_box_);

	quality_layout->addRow(
		tr("参考影像条件："),
		image_condition_combo_box_);

	quality_layout->addRow(
		tr("样本位置条件："),
		location_condition_combo_box_);

	quality_layout->addRow(
		consistent_evidence_check_box_);

	quality_layout->addRow(
		severe_issue_check_box_);

	quality_layout->addRow(
		calculate_quality_button_);

	quality_layout->addRow(
		tr("质量等级："),
		quality_level_combo_box_);

	quality_layout->addRow(
		quality_level_help_label_);

	reviewer_layout->addRow(
		tr("审核人："),
		reviewer_line_edit_);

	reviewer_layout->addRow(
		tr("备注："),
		review_note_text_edit_);

	auto* review_history_group_box =
		new QGroupBox(
			tr("确认历史"),
			page);

	auto* review_history_layout =
		new QVBoxLayout(
			review_history_group_box);

	toggle_review_history_button_ =
		new QPushButton(
			tr("展开确认历史（0）"),
			review_history_group_box);

	toggle_review_history_button_->setCheckable(true);
	toggle_review_history_button_->setChecked(false);
	toggle_review_history_button_->setEnabled(false);

	UiTheme::SetControlRole(
		toggle_review_history_button_,
		UiTheme::ControlRole::kText);

	review_history_layout->addWidget(
		toggle_review_history_button_,
		0,
		Qt::AlignLeft);

	review_history_table_widget_ =
		new QTableWidget(
			review_history_group_box);
	review_history_table_widget_->setAccessibleName(
		tr("确认历史表"));

	review_history_table_widget_->setAccessibleDescription(
		tr("只读历史记录表。"
			"可使用方向键浏览，按 Tab 键离开表格。"));

	review_history_table_widget_->setColumnCount(8);

	review_history_table_widget_->
		setHorizontalHeaderLabels(
			QStringList()
			<< tr("样本编号")
			<< tr("旧类别")
			<< tr("新类别")
			<< tr("状态")
			<< tr("质量等级")
			<< tr("确认人")
			<< tr("时间")
			<< tr("备注"));

	review_history_table_widget_->
		setEditTriggers(
			QAbstractItemView::NoEditTriggers);

	review_history_table_widget_->
		setSelectionBehavior(
			QAbstractItemView::SelectRows);

	// 历史表允许键盘选择和浏览，但不能编辑。
	review_history_table_widget_->
		setSelectionMode(
			QAbstractItemView::SingleSelection);

	review_history_table_widget_->
		setAlternatingRowColors(true);

	review_history_table_widget_->
		setWordWrap(false);

	review_history_table_widget_->
		setTabKeyNavigation(false);

	review_history_table_widget_->
		setTextElideMode(
			Qt::ElideRight);

	review_history_table_widget_->
		verticalHeader()->setVisible(false);

	const int history_row_height =
		std::max(
			32,
			review_history_table_widget_->
			fontMetrics().lineSpacing() + 12);

	review_history_table_widget_->
		verticalHeader()->setDefaultSectionSize(
			history_row_height);

	auto* history_header =
		review_history_table_widget_->
		horizontalHeader();

	history_header->setStretchLastSection(false);

	history_header->setSectionResizeMode(
		QHeaderView::ResizeToContents);

	history_header->setSectionResizeMode(
		6,
		QHeaderView::Interactive);

	history_header->setSectionResizeMode(
		7,
		QHeaderView::Stretch);

	review_history_table_widget_->
		setColumnWidth(6, 150);

	const int history_header_height =
		history_header->sizeHint().height();

	review_history_table_widget_->
		setMinimumHeight(
			history_header_height +
			history_row_height * 3 +
			2);

	review_history_table_widget_->
		setMaximumHeight(
			history_header_height +
			history_row_height * 6 +
			2);

	review_history_table_widget_->setVisible(false);

	review_history_layout->addWidget(
		review_history_table_widget_);

	review_save_error_label_ =
		new QLabel(page);

	review_save_error_label_->setWordWrap(true);

	UiTheme::SetFeedbackState(
		review_save_error_label_,
		UiTheme::FeedbackState::kNone);

	auto* button_layout =
		new QHBoxLayout();

	previous_sample_button_ =
		new QPushButton(page);

	next_sample_button_ =
		new QPushButton(page);

	save_review_button_ =
		new QPushButton(page);

	const QKeySequence previous_shortcut(
		Qt::ALT | Qt::Key_Left);

	const QKeySequence next_shortcut(
		Qt::ALT | Qt::Key_Right);

	const QKeySequence save_shortcut(
		Qt::CTRL | Qt::Key_Return);

	previous_sample_button_->setShortcut(
		previous_shortcut);

	next_sample_button_->setShortcut(
		next_shortcut);

	save_review_button_->setShortcut(
		save_shortcut);

	previous_sample_button_->setText(
		tr("上一条"));
	next_sample_button_->setText(
		tr("下一条"));
	save_review_button_->setText(
		tr("保存确认"));

	const auto set_shortcut_help =
		[this](
			QPushButton* button,
			const QString& description,
			const QKeySequence& shortcut) {
				if (button == nullptr) {
					return;
				}

				const QString shortcut_text =
					shortcut.toString(
						QKeySequence::NativeText);

				const QString help_text =
					tr("%1\n快捷键：%2")
					.arg(description, shortcut_text);

				button->setToolTip(help_text);
				button->setStatusTip(description);
				button->setAccessibleDescription(
					tr("%1，快捷键 %2")
					.arg(description, shortcut_text));
		};

	set_shortcut_help(
		previous_sample_button_,
		tr("切换到上一条样本"),
		previous_shortcut);
	set_shortcut_help(
		next_sample_button_,
		tr("切换到下一条样本"),
		next_shortcut);
	set_shortcut_help(
		save_review_button_,
		tr("保存当前样本确认结果"),
		save_shortcut);

	UiTheme::SetControlRole(
		previous_sample_button_,
		UiTheme::ControlRole::kText);

	UiTheme::SetControlRole(
		next_sample_button_,
		UiTheme::ControlRole::kText);

	UiTheme::SetControlRole(
		save_review_button_,
		UiTheme::ControlRole::kPrimary);

	button_layout->addWidget(
		previous_sample_button_);

	button_layout->addWidget(
		next_sample_button_);

	button_layout->addStretch();

	button_layout->addWidget(
		save_review_button_);

	auto* lower_widget =
		new QWidget(page);

	auto* lower_layout =
		new QVBoxLayout(lower_widget);

	lower_layout->setContentsMargins(
		0, 0, 0, 0);

	lower_layout->setSpacing(8);

	lower_layout->addWidget(
		details_group_box);

	lower_layout->addWidget(
		classification_group_box);

	lower_layout->addWidget(
		review_status_group_box);

	lower_layout->addWidget(
		quality_group_box);

	lower_layout->addWidget(
		reviewer_group_box);

	lower_layout->addStretch();

	auto* lower_scroll_area =
		new QScrollArea(page);

	lower_scroll_area->setWidgetResizable(true);
	lower_scroll_area->setFrameShape(
		QFrame::NoFrame);

	lower_scroll_area->
		setHorizontalScrollBarPolicy(
			Qt::ScrollBarAlwaysOff);

	lower_scroll_area->setWidget(
		lower_widget);

	// QStackedWidget 的第二页就是实际编辑器。
	sample_review_editor_widget_ =
		lower_scroll_area;

	sample_review_stack_ =
		new QStackedWidget(page);

	sample_review_empty_state_label_ =
		new QLabel(
			tr("尚未选择样本。\n"
				"请在上方样本表中选择一条记录，"
				"地图将同步定位到该样本。"),
			sample_review_stack_);

	sample_review_empty_state_label_->
		setAlignment(Qt::AlignCenter);

	sample_review_empty_state_label_->
		setWordWrap(true);

	UiTheme::SetTextRole(
		sample_review_empty_state_label_,
		UiTheme::TextRole::kSecondary);

	UiTheme::SetSurfaceRole(
		sample_review_empty_state_label_,
		UiTheme::SurfaceRole::kAlternate);

	sample_review_stack_->addWidget(
		sample_review_empty_state_label_);

	sample_review_stack_->addWidget(
		lower_scroll_area);

	sample_review_stack_->setCurrentWidget(
		sample_review_empty_state_label_);

	selected_sample_context_label_ =
		new QLabel(
			tr("当前未选择样本"),
			page);

	UiTheme::SetTextRole(
		selected_sample_context_label_,
		UiTheme::TextRole::kSectionTitle);

	page_layout->addWidget(
		sample_statistics_label_);

	page_layout->addWidget(
		sample_table_widget_,
		3);

	page_layout->addWidget(
		selected_sample_context_label_);

	page_layout->addWidget(
		sample_review_stack_,
		2);

	// 保存错误靠近保存操作。
	page_layout->addWidget(
		review_save_error_label_);

	// 导航和保存操作不放进滚动区，始终可见。
	page_layout->addLayout(
		button_layout);

	// 历史表位于表单滚动区之外，
	// 避免 QScrollArea 嵌套 QTableWidget。
	page_layout->addWidget(
		review_history_group_box);

	sample_confirmation_page_index_ =
		task_tab_widget_->addTab(
			page,
			tr("样本确认"));

	connect(
		toggle_review_history_button_,
		&QPushButton::toggled,
		this,
		[this](bool expanded) {
			if (review_history_table_widget_ ==
				nullptr) {
				return;
			}

			review_history_table_widget_->
				setVisible(expanded);

			if (expanded &&
				review_history_table_widget_->rowCount() > 0) {
				review_history_table_widget_->
					scrollToBottom();
			}

			const int history_count =
				task_state_.review_records.size();

			toggle_review_history_button_->setText(
				expanded
				? tr("收起确认历史（%1）")
				.arg(history_count)
				: tr("展开确认历史（%1）")
				.arg(history_count));
		});

	connect(
		sample_table_widget_,
		&QTableWidget::itemSelectionChanged,
		this,
		&RemoteSamplingValidator::
		HandleSampleTableSelectionChanged);

	connect(
		previous_sample_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandlePreviousSample);

	connect(
		next_sample_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleNextSample);

	connect(
		save_review_button_,
		&QPushButton::clicked,
		this,
		[this]() {
			SaveCurrentReview();
		});

	connect(
		ground_truth_label_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			ClearReviewValidationFeedback();
			MarkReviewFormDirty();
		});

	connect(
		reviewer_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			ClearReviewSaveFeedback();
			MarkReviewFormDirty();
		});

	connect(
		review_note_text_edit_,
		&QPlainTextEdit::textChanged,
		this,
		[this]() {
			ClearReviewSaveFeedback();
			MarkReviewFormDirty();
		});

	connect(
		review_status_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			ClearReviewSaveFeedback();
			MarkReviewFormDirty();
		});

	connect(
		confidence_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			ClearReviewSaveFeedback();
			HandleCalculateQuality();
		});

	connect(
		image_condition_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			ClearReviewSaveFeedback();
			HandleCalculateQuality();
		});

	connect(
		location_condition_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			ClearReviewSaveFeedback();
			HandleCalculateQuality();
		});

	connect(
		consistent_evidence_check_box_,
		&QCheckBox::toggled,
		this,
		[this](bool) {
			ClearReviewSaveFeedback();
			HandleCalculateQuality();
		});

	connect(
		severe_issue_check_box_,
		&QCheckBox::toggled,
		this,
		[this](bool) {
			ClearReviewSaveFeedback();
			HandleCalculateQuality();
		});

	connect(
		calculate_quality_button_,
		&QPushButton::clicked,
		this,
		[this]() {
			ClearReviewSaveFeedback();
			HandleCalculateQuality();
		});

	connect(
		quality_level_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			ClearReviewSaveFeedback();
			MarkReviewFormDirty();
		});

	QWidget::setTabOrder(
		sample_table_widget_,
		ground_truth_label_line_edit_);
	QWidget::setTabOrder(
		ground_truth_label_line_edit_,
		review_status_combo_box_);
	QWidget::setTabOrder(
		review_status_combo_box_,
		confidence_combo_box_);
	QWidget::setTabOrder(
		confidence_combo_box_,
		image_condition_combo_box_);
	QWidget::setTabOrder(
		image_condition_combo_box_,
		location_condition_combo_box_);
	QWidget::setTabOrder(
		location_condition_combo_box_,
		consistent_evidence_check_box_);
	QWidget::setTabOrder(
		consistent_evidence_check_box_,
		severe_issue_check_box_);
	QWidget::setTabOrder(
		severe_issue_check_box_,
		calculate_quality_button_);
	QWidget::setTabOrder(
		calculate_quality_button_,
		quality_level_combo_box_);
	QWidget::setTabOrder(
		quality_level_combo_box_,
		reviewer_line_edit_);
	QWidget::setTabOrder(
		reviewer_line_edit_,
		review_note_text_edit_);
	QWidget::setTabOrder(
		review_note_text_edit_,
		previous_sample_button_);
	QWidget::setTabOrder(
		previous_sample_button_,
		next_sample_button_);
	QWidget::setTabOrder(
		next_sample_button_,
		save_review_button_);
	QWidget::setTabOrder(
		save_review_button_,
		toggle_review_history_button_);

	QWidget::setTabOrder(
		toggle_review_history_button_,
		review_history_table_widget_);
	ClearSelectedSample();
}
