#pragma once

#include "src/core/core_types.h"
#include "src/core/map_display_types.h"

#include <memory>

#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QtGlobal>
#include <QtWidgets/QMainWindow>
#include <QtCore/QHash>

class MapCanvas;

namespace sampling {
	class RasterReader;
	class VectorReader;
	struct QualityFactors;
	enum class BatchTaskStatus;
}

// 保存界面原始文本，而不是只保存已解析数字。
// 这样四种方法的输入能分别保存和恢复。
struct SamplingDesignState {
	sampling::SamplingMethod method =
		sampling::SamplingMethod::kSimpleRandom;

	QString simple_random_sample_count =
		QStringLiteral("100");
	QString simple_random_seed =
		QStringLiteral("1");

	QString systematic_x_spacing =
		QStringLiteral("1000");
	QString systematic_y_spacing =
		QStringLiteral("1000");
	bool systematic_random_start = true;
	QString systematic_seed =
		QStringLiteral("1");

	sampling::StratificationSource stratification_source =
		sampling::StratificationSource::kClassificationMap;
	QString stratification_layer_path;
	QString stratification_field;
	sampling::AllocationMethod allocation_method =
		sampling::AllocationMethod::kProportional;
	QString stratified_sample_count =
		QStringLiteral("100");

	QString cluster_layer_path;
	QString cluster_id_field;
	QString cluster_count =
		QStringLiteral("1");
	QString samples_per_cluster =
		QStringLiteral("10");
};

struct ValidationTaskState {
	QString task_name =
		QStringLiteral("未命名任务");

	QString classification_map_path;
	QString study_area_path;
	QString sample_path;
	QString report_path;
	QString classification_crs_wkt;
	QString study_area_source_crs_wkt;
	QString study_area_coordinate_crs_wkt;
	QString sample_source_crs_wkt;
	QString sample_coordinate_crs_wkt;

	// 四种抽样方法各自的界面状态。
	SamplingDesignState sampling_design;

	// 地图、样本表和确认页共同使用的唯一 Sample 列表。
	QVector<sampling::Sample> samples;

	// 追加式确认历史；修改样本时不能覆盖旧记录。
	QVector<sampling::ReviewRecord> review_records;

	// 当前精度报告。has_valid_accuracy_report 为 true 时表示
	// 报告对应当前样本；为 false 但报告有数据时保留并标记为旧报告。
	sampling::AccuracyReport accuracy_report;
	bool has_valid_accuracy_report = false;

	bool classification_layer_visible = true;
	bool study_area_layer_visible = true;
	bool sample_layer_visible = true;

	int current_page_index = 0;
};

QT_BEGIN_NAMESPACE
class QAction;
class QCheckBox;
class QCloseEvent;
class QDockWidget;
class QPlainTextEdit;
class QProgressBar;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QThread;

namespace Ui {
	class RemoteSamplingValidatorClass;
}
QT_END_NAMESPACE

class RemoteSamplingValidator : public QMainWindow {
	Q_OBJECT

public:
	explicit RemoteSamplingValidator(QWidget* parent = nullptr);
	~RemoteSamplingValidator() override;

signals:
	void StudyAreaLoadRequested(const QString& file_path);

public slots:
	bool ApplyRasterDisplayData(
		const QString& file_path,
		const sampling::RasterDisplayData& data);

	bool ApplyStudyAreaDisplayData(
		const QString& file_path,
		const sampling::StudyAreaDisplayData& data);

	void ApplyStudyAreaLoadResult(
		const QString& file_path,
		bool ok,
		const QString& error_message,
		const QString& geometry_type,
		qint64 feature_count,
		const QString& coordinate_system,
		const QString& extent);

protected:
	void closeEvent(
		QCloseEvent* event) override;

private:
	void HandleNewTask();
	void HandleOpenTask();
	void HandleSaveTask();

	bool SaveTask();
	bool SaveTaskToFile(
		const QString& file_path);

	bool ReadTaskFile(
		const QString& file_path,
		ValidationTaskState* state,
		QString* error_message) const;

	bool ValidateTaskReferences(
		const ValidationTaskState& state,
		QString* error_message) const;

	bool RestoreTaskState(
		const ValidationTaskState& state,
		QString* error_message);

	bool MaybeContinueWithUnsavedChanges();

	bool LoadClassificationMap(
		const QString& file_path);

	bool LoadStudyArea(
		const QString& file_path);

	bool LoadSamplePoints(
		const QString& file_path,
		const QString& explicit_source_crs =
		QString());
	void RefreshTaskHomePage();

	void SetMetadataTreeEmptyState(
		QTreeWidget* tree_widget,
		const QString& message);
	void ResetTaskUi();
	void ClearSamplesAndReport(
		const QString& reason);
	void ClearStudyAreaAndDependentState(
		const QString& reason);
	void RestoreLayerVisibility();
	void MarkDirty();
	void SetDirty(bool dirty);
	void UpdateWindowTitle();

	void AppendLog(const QString& message);
	void HandleAddClassificationMap();
	void HandleAddStudyArea();
	void HandleImportSamplePoints();
	void HandleExportSamplePoints();
	void HandleConvertVectorFile();
	void HandleConvertRasterFile();
	void HandleStudyAreaLoadRequested(
		const QString& file_path);
	void CheckCoreEnvironment();
	void CreateActions();
	void CreateCentralArea();
	void CreateDockWidgets();
	void CreateMenus();
	void CreateToolBar();
	void InitializeStatusBar();
	void ShowAboutDialog();

	void CreateSamplingDesignPage();
	QWidget* CreateStratifiedSamplingPage();
	QWidget* CreateClusterSamplingPage();
	QWidget* CreateStratifiedSamplingPreviewPage();
	QWidget* CreateClusterSamplingPreviewPage();

	void RefreshSamplingDesign();

	bool ValidateSamplingParameters(
		sampling::SamplingParameters* parameters,
		QStringList* errors,
		bool require_preview = true,
		bool require_current_study_area = true,
		QHash<QWidget*, QStringList>* field_errors = nullptr) const;

	void ApplySamplingFieldErrors(
		const QHash<QWidget*, QStringList>& field_errors);

	void FocusFirstInvalidSamplingField(
		const QHash<QWidget*, QStringList>& field_errors);

	void HandleSamplingControlsChanged();
	void CaptureSamplingDesignState();
	void RestoreSamplingDesignControls(
		const SamplingDesignState& state);

	void InvalidateStratumPlan();
	void InvalidateClusterInfo();

	void HandleBrowseStratificationLayer();
	void HandleBrowseClusterLayer();
	void HandleRefreshStratumPlan();
	void HandleRefreshClusterInfo();

	void PopulateFieldComboBox(
		QComboBox* combo_box,
		const QStringList& fields,
		const QString& preferred_field);

	void SetSamplingBusy(
		bool busy,
		const QString& progress_text = QString());
	void HandleGenerateSamples();

	sampling::OperationResult RequestVectorFieldsFromStudentB(
		const QString& file_path,
		QStringList* fields) const;

	sampling::OperationResult RequestStratumPlanFromStudentB(
		const sampling::SamplingParameters& parameters,
		QVector<sampling::StratumPlanRow>* plan) const;

	sampling::OperationResult
		RequestAvailableClusterCountFromStudentB(
			const QString& file_path,
			const QString& field_name,
			int* available_cluster_count) const;

	sampling::OperationResult RequestSamplesFromStudentB(
		sampling::SamplingMethod method,
		const sampling::SamplingParameters& parameters,
		QVector<sampling::Sample>* samples) const;

	// 精度评价页。
	void CreateAccuracyEvaluationPage();
	void HandleGenerateAccuracyReport();
	void HandleExportInterpretationResults();
	void HandleExportAccuracyReport();
	void HandleExportResultPackage();
	void RefreshAccuracyEvaluationPage();
	void DisplayAccuracyReport(
		const sampling::AccuracyReport& report);
	void InvalidateAccuracyReport(
		const QString& reason);
	void ClearAccuracyReport(
		const QString& reason);

	sampling::OperationResult
		RequestAccuracyReportFromStudentB(
			const QVector<sampling::Sample>& samples,
			sampling::AccuracyReport* report) const;

	// 批处理页。
	void CreateBatchProcessingPage();
	void HandleAddBatchTasks();
	void HandleRemoveBatchTask();
	void HandleClearQueuedBatchTasks();
	void HandleStartBatchTasks();
	void HandleRetryFailedBatchTasks();
	void HandleShowBatchError();

	void AddBatchTaskRow(
		const QString& input_path,
		const QString& output_directory);

	int FindBatchTaskRow(
		int task_id) const;

	sampling::BatchTaskStatus BatchTaskStatusAt(
		int row) const;

	QString BatchTaskStatusText(
		sampling::BatchTaskStatus status) const;

	void SetBatchTaskStatus(
		int row,
		sampling::BatchTaskStatus status,
		int progress,
		const QString& error_message);

	void ApplyBatchTaskResult(
		int row,
		bool completed,
		const QString& output_path,
		int sample_count,
		const QString& completion_time,
		const QString& error_message);

	void UpdateBatchButtons();

	void CreateSampleConfirmationPage();

	void RefreshSampleViews();
	void RefreshSampleTable();
	void RefreshSampleStatistics();
	void RefreshReviewHistoryTable();
	void UpdateSampleLayerNode();

	bool SelectSampleIndex(int sample_index);
	void HandleMapSampleSelected(int sample_index);
	void HandleSampleTableSelectionChanged();
	void HandlePreviousSample();
	void HandleNextSample();

	sampling::QualityFactors
		BuildQualityFactorsFromForm() const;
	void HandleCalculateQuality();

	void LoadSelectedSampleIntoForm();
	void ClearSelectedSample();
	void ClearReviewSaveFeedback();
	void ClearReviewValidationFeedback();
	void MarkReviewFormDirty();
	bool MaybeResolveUnsavedReview();
	bool SaveCurrentReview();
	void ShowClassificationMapError(
		const QString& file_path,
		const QString& reason);
	void ShowStudyAreaError(
		const QString& file_path,
		const QString& reason);

	void ShowSamplePointsError(
		const QString& file_path,
		const QString& reason);

	bool TrySetRasterDisplayData(
		const sampling::RasterDisplayData& data,
		const QString& source_path);
	
	bool TrySetStudyAreaDisplayData(
		const sampling::StudyAreaDisplayData& data,
		const QString& source_path);

	void HandleLayerItemChanged(
		QTreeWidgetItem* item,
		int column);

	void HandleCurrentLayerChanged(
		QTreeWidgetItem* current,
		QTreeWidgetItem* previous);

	Ui::RemoteSamplingValidatorClass* ui_ = nullptr;

	// 菜单和工具栏动作。
	QAction* new_task_action_ = nullptr;
	QAction* open_task_action_ = nullptr;
	QAction* save_task_action_ = nullptr;
	QAction* exit_action_ = nullptr;
	QAction* add_classification_map_action_ = nullptr;
	QAction* add_study_area_action_ = nullptr;
	QAction* import_sample_points_action_ = nullptr;
	QAction* export_sample_points_action_ = nullptr;
	QAction* convert_vector_file_action_ = nullptr;
	QAction* convert_raster_file_action_ = nullptr;
	QAction* zoom_in_action_ = nullptr;
	QAction* zoom_out_action_ = nullptr;
	QAction* pan_action_ = nullptr;
	QAction* fit_classification_action_ = nullptr;
	QAction* fit_study_area_action_ = nullptr;
	QAction* about_action_ = nullptr;

	// 主页面控件。
	// 任务首页。
	QLabel* task_home_task_label_ = nullptr;
	QTreeWidget* task_home_status_tree_widget_ = nullptr;
	QLabel* task_home_next_step_label_ = nullptr;
	QPushButton* task_home_primary_button_ = nullptr;
	bool has_active_task_ = false;

	QSplitter* main_splitter_ = nullptr;
	MapCanvas* map_canvas_ = nullptr;
	QTabWidget* task_tab_widget_ = nullptr;
	QTreeWidget* classification_metadata_tree_widget_ = nullptr;
	QTreeWidget* study_area_metadata_tree_widget_ = nullptr;
	QTreeWidget* sample_metadata_tree_widget_ = nullptr;
	int data_import_page_index_ = -1;
	int accuracy_evaluation_page_index_ = -1;

	// 抽样设计页。
	QComboBox* sampling_method_combo_box_ = nullptr;
	QStackedWidget* sampling_parameter_stack_ = nullptr;
	QStackedWidget* sampling_preview_stack_ = nullptr;

	QLineEdit* sample_count_line_edit_ = nullptr;
	QLineEdit* simple_random_seed_line_edit_ = nullptr;

	QLineEdit* x_spacing_line_edit_ = nullptr;
	QLineEdit* y_spacing_line_edit_ = nullptr;
	QCheckBox* random_start_offset_check_box_ = nullptr;
	QLineEdit* systematic_seed_line_edit_ = nullptr;

	// 分层随机抽样。
	QComboBox* stratification_source_combo_box_ = nullptr;
	QWidget* external_stratification_widget_ = nullptr;
	QLineEdit* stratification_layer_path_line_edit_ = nullptr;
	QPushButton* browse_stratification_layer_button_ = nullptr;
	QComboBox* stratification_field_combo_box_ = nullptr;
	QComboBox* allocation_method_combo_box_ = nullptr;
	QLineEdit* stratified_sample_count_line_edit_ = nullptr;
	QPushButton* refresh_stratum_plan_button_ = nullptr;
	QTableWidget* stratum_plan_table_widget_ = nullptr;
	QLabel* stratum_plan_status_label_ = nullptr;

	// 整群抽样。
	QLineEdit* cluster_layer_path_line_edit_ = nullptr;
	QPushButton* browse_cluster_layer_button_ = nullptr;
	QComboBox* cluster_id_field_combo_box_ = nullptr;
	QLineEdit* cluster_count_line_edit_ = nullptr;
	QLineEdit* samples_per_cluster_line_edit_ = nullptr;
	QPushButton* refresh_cluster_info_button_ = nullptr;
	QLabel* available_cluster_count_label_ = nullptr;

	QHash<QWidget*, QLabel*> sampling_field_error_labels_;
	QLabel* sampling_summary_label_ = nullptr;
	QLabel* sampling_error_label_ = nullptr;
	QProgressBar* sampling_progress_bar_ = nullptr;
	QPushButton* generate_samples_button_ = nullptr;

	int sampling_design_page_index_ = -1;
	bool is_sampling_busy_ = false;
	bool is_restoring_sampling_controls_ = false;

	QVector<sampling::StratumPlanRow> stratum_plan_;
	bool stratum_plan_valid_ = false;

	int available_cluster_count_ = -1;
	bool cluster_info_valid_ = false;

	// 样本确认页。
	QTableWidget* sample_table_widget_ = nullptr;
	QLabel* sample_statistics_label_ = nullptr;

	QStackedWidget* sample_review_stack_ = nullptr;
	QLabel* sample_review_empty_state_label_ = nullptr;
	QWidget* sample_review_editor_widget_ = nullptr;
	QLabel* selected_sample_context_label_ = nullptr;

	QLabel* selected_sample_id_label_ = nullptr;
	QLabel* selected_coordinate_label_ = nullptr;
	QLabel* selected_method_label_ = nullptr;
	QLabel* selected_classified_label_ = nullptr;
	QLabel* sample_value_error_label_ = nullptr;

	QLineEdit* ground_truth_label_line_edit_ = nullptr;
	QLabel* ground_truth_label_error_label_ = nullptr;
	QComboBox* review_status_combo_box_ = nullptr;

	QLabel* quality_score_label_ = nullptr;
	QComboBox* confidence_combo_box_ = nullptr;
	QComboBox* image_condition_combo_box_ = nullptr;
	QComboBox* location_condition_combo_box_ = nullptr;
	QCheckBox* consistent_evidence_check_box_ = nullptr;
	QCheckBox* severe_issue_check_box_ = nullptr;
	QComboBox* quality_level_combo_box_ = nullptr;
	QPushButton* calculate_quality_button_ = nullptr;
	QLabel* quality_level_help_label_ = nullptr;

	QLineEdit* reviewer_line_edit_ = nullptr;
	QPlainTextEdit* review_note_text_edit_ = nullptr;

	QLabel* review_save_error_label_ = nullptr;
	QPushButton* toggle_review_history_button_ = nullptr;
	QTableWidget* review_history_table_widget_ = nullptr;

	QPushButton* previous_sample_button_ = nullptr;
	QPushButton* next_sample_button_ = nullptr;
	QPushButton* save_review_button_ = nullptr;

	int sample_confirmation_page_index_ = -1;
	int selected_sample_index_ = -1;

	bool is_syncing_sample_selection_ = false;
	bool is_loading_review_form_ = false;
	bool review_form_dirty_ = false;

	// 精度评价页。
	QLabel* accuracy_empty_state_label_ = nullptr;
	QLabel* accuracy_summary_label_ = nullptr;
	QTableWidget* confusion_matrix_table_widget_ = nullptr;
	QTableWidget* class_accuracy_table_widget_ = nullptr;
	QPushButton* generate_accuracy_report_button_ = nullptr;
	QPushButton* export_samples_result_button_ = nullptr;
	QPushButton* export_interpretation_results_button_ = nullptr;
	QPushButton* export_accuracy_report_button_ = nullptr;
	QPushButton* export_result_package_button_ = nullptr;

	// 批处理页。
	QTableWidget* batch_task_table_widget_ = nullptr;
	QLabel* batch_summary_label_ = nullptr;
	QLabel* batch_availability_label_ = nullptr;
	QPushButton* add_batch_task_button_ = nullptr;
	QPushButton* remove_batch_task_button_ = nullptr;
	QPushButton* clear_queued_batch_tasks_button_ = nullptr;
	QPushButton* start_batch_tasks_button_ = nullptr;
	QPushButton* retry_failed_batch_tasks_button_ = nullptr;
	QPushButton* show_batch_error_button_ = nullptr;

	int next_batch_task_id_ = 1;
	bool is_batch_running_ = false;
	QThread* batch_thread_ = nullptr;

	// 停靠窗口。
	QDockWidget* layer_dock_widget_ = nullptr;
	QDockWidget* log_dock_widget_ = nullptr;
	QTreeWidget* layer_tree_widget_ = nullptr;
	QTreeWidgetItem* classification_layer_item_ = nullptr;
	QTreeWidgetItem* study_area_layer_item_ = nullptr;
	QTreeWidgetItem* sample_points_layer_item_ = nullptr;
	QPlainTextEdit* log_text_edit_ = nullptr;

	// 当前任务的唯一持久化状态。
	ValidationTaskState task_state_;

	// 当前 JSON 工程文件路径，不写入工程文件内容。
	QString current_project_path_;

	bool is_dirty_ = false;
	bool is_restoring_state_ = false;

	// 当前成功加载的底层读取对象。
	std::unique_ptr<sampling::RasterReader> raster_reader_;
	std::unique_ptr<sampling::VectorReader> vector_reader_;
};
