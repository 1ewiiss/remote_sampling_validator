#pragma once

#include "src/core/core_types.h"
#include "src/core/batch_job.h"
#include "src/core/map_display_types.h"

#include <memory>

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QtGlobal>
#include <QtWidgets/QMainWindow>
#include <QtCore/QHash>

class MapCanvas;

namespace sampling {
	class BatchJobRunner;
	class RasterReader;
	class VectorReader;
	struct QualityFactors;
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

struct BatchDefaultsState {
	int operation = static_cast<int>(sampling::BatchOperation::kImport);
	int dataset_type = static_cast<int>(sampling::BatchDatasetType::kRaster);
	QString source_crs = QStringLiteral("EPSG:4326");
	QString target_crs = QStringLiteral("EPSG:4326");
	int clip_mode = static_cast<int>(sampling::BatchClipMode::kNone);
	QString study_area_path;
	QString output_directory;
	int concurrency = 1;
	int resampling = static_cast<int>(sampling::RasterResampling::kNearest);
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
	bool legacy_sample_crs_assumed = false;
	QStringList compatibility_warnings;

	// 四种抽样方法各自的界面状态。
	SamplingDesignState sampling_design;
	BatchDefaultsState batch_defaults;
	QJsonObject seed47;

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

namespace remote_sampling_validator_internal {
	QString Seed47ProgressText(const QJsonObject& event);
	QString ValidateSeed47Project(const QJsonValue& value);
}

QT_BEGIN_NAMESPACE
class QAction;
class QCheckBox;
class QCloseEvent;
class QDockWidget;
class QPlainTextEdit;
class QProgressBar;
class QSplitter;
class QSpinBox;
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

/**
 * @brief Owns the desktop workflow, widgets, task state, and batch coordination.
 *
 * Public slots and private handlers run on the GUI thread. File-selection and
 * confirmation handlers may show modal dialogs; GIS-heavy operations are
 * submitted to BatchJobRunner and return without opening datasets on the GUI
 * thread. Successful mutations mark the project dirty and refresh dependents.
 */
class RemoteSamplingValidator : public QMainWindow {
	Q_OBJECT

public:
	/**
	 * @brief Creates an instance with an empty, valid initial state.
	 */
	explicit RemoteSamplingValidator(QWidget* parent = nullptr);
	/**
	 * @brief Releases resources owned by this instance.
	 */
	~RemoteSamplingValidator() override;

signals:
	/**
	 * @brief Emits a request to load the selected study-area dataset asynchronously.
	 */
	void StudyAreaLoadRequested(const QString& file_path);

public slots:
	/**
	 * @brief Applies raster display data after validating all required invariants.
	 */
	bool ApplyRasterDisplayData(
		const QString& file_path,
		const sampling::RasterDisplayData& data);

	/**
	 * @brief Applies study area display data after validating all required invariants.
	 */
	bool ApplyStudyAreaDisplayData(
		const QString& file_path,
		const sampling::StudyAreaDisplayData& data);

	/**
	 * @brief Applies study area load result after validating all required invariants.
	 */
	void ApplyStudyAreaLoadResult(
		const QString& file_path,
		bool ok,
		const QString& error_message,
		const QString& geometry_type,
		qint64 feature_count,
		const QString& coordinate_system,
		const QString& extent);

protected:
	/**
	 * @brief Closes owned resources and resets the object to its empty state.
	 */
	void closeEvent(
		QCloseEvent* event) override;

private:
	/**
	 * @brief Handles the new task UI action and updates the affected task state.
	 */
	void HandleNewTask();
	/**
	 * @brief Handles the open task UI action and updates the affected task state.
	 */
	void HandleOpenTask();
	/**
	 * @brief Handles the save task UI action and updates the affected task state.
	 */
	void HandleSaveTask();

	/**
	 * @brief Saves task while preserving the previous destination on failure.
	 */
	bool SaveTask();
	/**
	 * @brief Saves task to file while preserving the previous destination on failure.
	 */
	bool SaveTaskToFile(
		const QString& file_path);

	/**
	 * @brief Reads task file without transferring ownership of caller inputs.
	 */
	bool ReadTaskFile(
		const QString& file_path,
		ValidationTaskState* state,
		QString* error_message) const;

	/**
	 * @brief Validates task references without publishing partial output on failure.
	 */
	bool ValidateTaskReferences(
		ValidationTaskState* state,
		QString* error_message) const;

	/**
	 * @brief Restores task state from validated persisted state.
	 */
	bool RestoreTaskState(
		const ValidationTaskState& state,
		QString* error_message);

	/**
	 * @brief Provides the maybe continue with unsaved changes interface contract.
	 */
	bool MaybeContinueWithUnsavedChanges();

	/**
	 * @brief Loads classification map and replaces current state only after validation succeeds.
	 */
	bool LoadClassificationMap(
		const QString& file_path);

	/**
	 * @brief Loads study area and replaces current state only after validation succeeds.
	 */
	bool LoadStudyArea(
		const QString& file_path);

	/**
	 * @brief Loads sample points and replaces current state only after validation succeeds.
	 */
	bool LoadSamplePoints(
		const QString& file_path,
		const QString& explicit_source_crs =
		QString());
	/**
	 * @brief Rebuilds the task home page view from the current task state.
	 */
	void RefreshTaskHomePage();

	/**
	 * @brief Updates metadata tree empty state and its dependent state.
	 */
	void SetMetadataTreeEmptyState(
		QTreeWidget* tree_widget,
		const QString& message);
	/**
	 * @brief Resets task ui to its initial state.
	 */
	void ResetTaskUi();
	/**
	 * @brief Clears samples and report and invalidates dependent state.
	 */
	void ClearSamplesAndReport(
		const QString& reason);
	/**
	 * @brief Clears study area and dependent state and invalidates dependent state.
	 */
	void ClearStudyAreaAndDependentState(
		const QString& reason);
	/**
	 * @brief Restores layer visibility from validated persisted state.
	 */
	void RestoreLayerVisibility();
	void MountOverlayClassificationLayer(
		const QString& file_path,
		const sampling::RasterDisplayData& data);
	void MountBatchRasterOutput(
		const QString& file_path);
	/**
	 * @brief Provides the mark dirty interface contract.
	 */
	void MarkDirty();
	/**
	 * @brief Updates dirty and its dependent state.
	 */
	void SetDirty(bool dirty);
	/**
	 * @brief Updates window title to match current model state.
	 */
	void UpdateWindowTitle();

	/**
	 * @brief Provides the append log interface contract.
	 */
	void AppendLog(const QString& message);
	/**
	 * @brief Handles the add classification map UI action and updates the affected task state.
	 */
	void HandleAddClassificationMap();
	/**
	 * @brief Handles the add study area UI action and updates the affected task state.
	 */
	void HandleAddStudyArea();
	/**
	 * @brief Handles the import sample points UI action and updates the affected task state.
	 */
	void HandleImportSamplePoints();
	/**
	 * @brief Handles the export sample points UI action and updates the affected task state.
	 */
	void HandleExportSamplePoints();
	/**
	 * @brief Handles the convert vector file UI action and updates the affected task state.
	 */
	void HandleConvertVectorFile();
	/**
	 * @brief Handles the convert raster file UI action and updates the affected task state.
	 */
	void HandleConvertRasterFile();
	/**
	 * @brief Handles the study area load requested UI action and updates the affected task state.
	 */
	void HandleStudyAreaLoadRequested(
		const QString& file_path);
	/**
	 * @brief Provides the check core environment interface contract.
	 */
	void CheckCoreEnvironment();
	/**
	 * @brief Creates and connects the actions user-interface elements.
	 */
	void CreateActions();
	/**
	 * @brief Creates and connects the central area user-interface elements.
	 */
	void CreateCentralArea();
	int CreateSeed47Page(MapCanvas* map);
	bool Seed47Busy(bool review_only = false) const;
	void CaptureSeed47State();
	QStringList RestoreSeed47State();
	QWidget* seed47_page_ = nullptr;
	/**
	 * @brief Creates and connects the dock widgets user-interface elements.
	 */
	void CreateDockWidgets();
	/**
	 * @brief Creates and connects the menus user-interface elements.
	 */
	void CreateMenus();
	/**
	 * @brief Creates and connects the tool bar user-interface elements.
	 */
	void CreateToolBar();
	/**
	 * @brief Provides the initialize status bar interface contract.
	 */
	void InitializeStatusBar();
	/**
	 * @brief Shows about dialog using the current application state.
	 */
	void ShowAboutDialog();

	/**
	 * @brief Creates and connects the sampling design page user-interface elements.
	 */
	void CreateSamplingDesignPage();
	/**
	 * @brief Creates and connects the stratified sampling page user-interface elements.
	 */
	QWidget* CreateStratifiedSamplingPage();
	/**
	 * @brief Creates and connects the cluster sampling page user-interface elements.
	 */
	QWidget* CreateClusterSamplingPage();
	/**
	 * @brief Creates and connects the stratified sampling preview page user-interface elements.
	 */
	QWidget* CreateStratifiedSamplingPreviewPage();
	/**
	 * @brief Creates and connects the cluster sampling preview page user-interface elements.
	 */
	QWidget* CreateClusterSamplingPreviewPage();

	/**
	 * @brief Rebuilds the sampling design view from the current task state.
	 */
	void RefreshSamplingDesign();

	/**
	 * @brief Validates sampling parameters without publishing partial output on failure.
	 */
	bool ValidateSamplingParameters(
		sampling::SamplingParameters* parameters,
		QStringList* errors,
		bool require_preview = true,
		bool require_current_study_area = true,
		QHash<QWidget*, QStringList>* field_errors = nullptr) const;

	/**
	 * @brief Applies sampling field errors after validating all required invariants.
	 */
	void ApplySamplingFieldErrors(
		const QHash<QWidget*, QStringList>& field_errors);

	/**
	 * @brief Provides the focus first invalid sampling field interface contract.
	 */
	void FocusFirstInvalidSamplingField(
		const QHash<QWidget*, QStringList>& field_errors);

	/**
	 * @brief Handles the sampling controls changed UI action and updates the affected task state.
	 */
	void HandleSamplingControlsChanged();
	/**
	 * @brief Captures sampling design state for later persistence or restoration.
	 */
	void CaptureSamplingDesignState();
	/**
	 * @brief Restores sampling design controls from validated persisted state.
	 */
	void RestoreSamplingDesignControls(
		const SamplingDesignState& state);

	/**
	 * @brief Provides the invalidate stratum plan interface contract.
	 */
	void InvalidateStratumPlan();
	/**
	 * @brief Provides the invalidate cluster info interface contract.
	 */
	void InvalidateClusterInfo();

	/**
	 * @brief Handles the browse stratification layer UI action and updates the affected task state.
	 */
	void HandleBrowseStratificationLayer();
	/**
	 * @brief Handles the browse cluster layer UI action and updates the affected task state.
	 */
	void HandleBrowseClusterLayer();
	/**
	 * @brief Handles the refresh stratum plan UI action and updates the affected task state.
	 */
	void HandleRefreshStratumPlan();
	/**
	 * @brief Handles the refresh cluster info UI action and updates the affected task state.
	 */
	void HandleRefreshClusterInfo();

	/**
	 * @brief Applies a background stratum-plan refresh result on the GUI thread.
	 */
	void ApplyStratumPlanRefreshResult(
		quint64 generation,
		bool ok,
		const QString& message,
		const QVector<sampling::StratumPlanRow>& plan);

	/**
	 * @brief Applies a background cluster-info refresh result on the GUI thread.
	 */
	void ApplyClusterInfoRefreshResult(
		quint64 generation,
		bool ok,
		const QString& message,
		int available_count);

	/**
	 * @brief Applies a background sample-generation result on the GUI thread.
	 */
	void ApplySampleGenerationResult(
		quint64 generation,
		sampling::SamplingMethod method,
		bool ok,
		const QString& message,
		const QVector<sampling::Sample>& samples);

	/**
	 * @brief Provides the populate field combo box interface contract.
	 */
	void PopulateFieldComboBox(
		QComboBox* combo_box,
		const QStringList& fields,
		const QString& preferred_field);

	/**
	 * @brief Updates sampling busy and its dependent state.
	 */
	void SetSamplingBusy(
		bool busy,
		const QString& progress_text = QString());
	/**
	 * @brief Handles the generate samples UI action and updates the affected task state.
	 */
	void HandleGenerateSamples();

	/**
	 * @brief Requests vector fields from student b and returns only validated output.
	 */
	sampling::OperationResult RequestVectorFieldsFromStudentB(
		const QString& file_path,
		QStringList* fields) const;

	/**
	 * @brief Requests stratum plan from student b and returns only validated output.
	 */
	sampling::OperationResult RequestStratumPlanFromStudentB(
		const sampling::SamplingParameters& parameters,
		QVector<sampling::StratumPlanRow>* plan) const;

	sampling::OperationResult
		/**
		 * @brief Requests available cluster count from student b and returns only validated output.
		 */
		RequestAvailableClusterCountFromStudentB(
			const QString& file_path,
			const QString& field_name,
			int* available_cluster_count) const;

	/**
	 * @brief Requests samples from student b and returns only validated output.
	 */
	sampling::OperationResult RequestSamplesFromStudentB(
		sampling::SamplingMethod method,
		const sampling::SamplingParameters& parameters,
		QVector<sampling::Sample>* samples) const;

	// 样本精度评估页。
	/**
	 * @brief Creates and connects the accuracy evaluation page user-interface elements.
	 */
	void CreateAccuracyEvaluationPage();
	/**
	 * @brief Handles the generate accuracy report UI action and updates the affected task state.
	 */
	void HandleGenerateAccuracyReport();
	/**
	 * @brief Handles the export interpretation results UI action and updates the affected task state.
	 */
	void HandleExportInterpretationResults();
	/**
	 * @brief Handles the export accuracy report UI action and updates the affected task state.
	 */
	void HandleExportAccuracyReport();
	/**
	 * @brief Handles the export result package UI action and updates the affected task state.
	 */
	void HandleExportResultPackage();
	/**
	 * @brief Rebuilds the accuracy evaluation page view from the current task state.
	 */
	void RefreshAccuracyEvaluationPage();
	/**
	 * @brief Displays accuracy report without changing persisted data.
	 */
	void DisplayAccuracyReport(
		const sampling::AccuracyReport& report);
	/**
	 * @brief Provides the invalidate accuracy report interface contract.
	 */
	void InvalidateAccuracyReport(
		const QString& reason);
	/**
	 * @brief Clears accuracy report and invalidates dependent state.
	 */
	void ClearAccuracyReport(
		const QString& reason);

	sampling::OperationResult
		/**
		 * @brief Requests accuracy report from student b and returns only validated output.
		 */
		RequestAccuracyReportFromStudentB(
			const QVector<sampling::Sample>& samples,
			sampling::AccuracyReport* report) const;

	// 批处理页。
	/**
	 * @brief Creates and connects the batch processing page user-interface elements.
	 */
	void CreateBatchProcessingPage();
	/**
	 * @brief Handles the add batch tasks UI action and updates the affected task state.
	 */
	void HandleAddBatchTasks();
	/**
	 * @brief Handles the remove batch task UI action and updates the affected task state.
	 */
	void HandleRemoveBatchTask();
	/**
	 * @brief Handles the clear queued batch tasks UI action and updates the affected task state.
	 */
	void HandleClearQueuedBatchTasks();
	/**
	 * @brief Handles the start batch tasks UI action and updates the affected task state.
	 */
	void HandleStartBatchTasks();
	bool ConfirmBatchOutputs(QVector<sampling::BatchJobRequest>* requests);
	void SubmitBatchRequests(const QVector<sampling::BatchJobRequest>& requests, int concurrency);
	/**
	 * @brief Handles the cancel batch tasks UI action and updates the affected task state.
	 */
	void HandleCancelBatchTasks();
	/**
	 * @brief Handles the retry failed batch tasks UI action and updates the affected task state.
	 */
	void HandleRetryFailedBatchTasks();
	/**
	 * @brief Handles the show batch error UI action and updates the affected task state.
	 */
	void HandleShowBatchError();
	/**
	 * @brief Handles the browse batch study area UI action and updates the affected task state.
	 */
	void HandleBrowseBatchStudyArea();
	/**
	 * @brief Handles the browse batch output directory UI action and updates the affected task state.
	 */
	void HandleBrowseBatchOutputDirectory();
	/**
	 * @brief Updates batch operation controls to match current model state.
	 */
	void UpdateBatchOperationControls();
	/**
	 * @brief Captures batch defaults for later persistence or restoration.
	 */
	void CaptureBatchDefaults();
	/**
	 * @brief Restores batch defaults from validated persisted state.
	 */
	void RestoreBatchDefaults();
	/**
	 * @brief Submits conversion job for asynchronous worker execution.
	 */
	void SubmitConversionJob(const sampling::BatchJobRequest& request);

	/**
	 * @brief Provides the add batch task row interface contract.
	 */
	void AddBatchTaskRow(
		const QString& input_path,
		const QString& output_directory);

	/**
	 * @brief Builds batch requests from the current validated inputs.
	 */
	bool BuildBatchRequests(
		QVector<sampling::BatchJobRequest>* requests,
		QString* error_message) const;

	/**
	 * @brief Finds batch task row without transferring ownership.
	 */
	int FindBatchTaskRow(
		int task_id) const;

	/**
	 * @brief Provides the batch task status at interface contract.
	 */
	sampling::BatchJobStatus BatchTaskStatusAt(
		int row) const;

	/**
	 * @brief Provides the batch task status text interface contract.
	 */
	QString BatchTaskStatusText(
		sampling::BatchJobStatus status) const;

	/**
	 * @brief Updates batch task status and its dependent state.
	 */
	void SetBatchTaskStatus(
		int row,
		sampling::BatchJobStatus status,
		int progress,
		const QString& error_message);

	/**
	 * @brief Applies batch task result after validating all required invariants.
	 */
	void ApplyBatchTaskResult(
		int row,
		sampling::BatchJobStatus status,
		const QString& output_path,
		int sample_count,
		const QString& completion_time,
		const QString& error_message);

	/**
	 * @brief Updates batch buttons to match current model state.
	 */
	void UpdateBatchButtons();

	/**
	 * @brief Creates and connects the sample confirmation page user-interface elements.
	 */
	void CreateSampleConfirmationPage();

	/**
	 * @brief Rebuilds the sample views view from the current task state.
	 */
	void RefreshSampleViews();
	/**
	 * @brief Rebuilds the sample table view from the current task state.
	 */
	void RefreshSampleTable();
	/**
	 * @brief Rebuilds the sample statistics view from the current task state.
	 */
	void RefreshSampleStatistics();
	/**
	 * @brief Rebuilds the review history table view from the current task state.
	 */
	void RefreshReviewHistoryTable();
	/**
	 * @brief Updates sample layer node to match current model state.
	 */
	void UpdateSampleLayerNode();

	/**
	 * @brief Selects sample index and synchronizes dependent views.
	 */
	bool SelectSampleIndex(int sample_index);
	/**
	 * @brief Handles the map sample selected UI action and updates the affected task state.
	 */
	void HandleMapSampleSelected(int sample_index);
	/**
	 * @brief Handles the sample table selection changed UI action and updates the affected task state.
	 */
	void HandleSampleTableSelectionChanged();
	/**
	 * @brief Handles the previous sample UI action and updates the affected task state.
	 */
	void HandlePreviousSample();
	/**
	 * @brief Handles the next sample UI action and updates the affected task state.
	 */
	void HandleNextSample();

	sampling::QualityFactors
		/**
		 * @brief Builds quality factors from form from the current validated inputs.
		 */
		BuildQualityFactorsFromForm() const;
	/**
	 * @brief Handles the calculate quality UI action and updates the affected task state.
	 */
	void HandleCalculateQuality();

	/**
	 * @brief Loads selected sample into form and replaces current state only after validation succeeds.
	 */
	void LoadSelectedSampleIntoForm();
	/**
	 * @brief Clears selected sample and invalidates dependent state.
	 */
	void ClearSelectedSample();
	/**
	 * @brief Clears review save feedback and invalidates dependent state.
	 */
	void ClearReviewSaveFeedback();
	/**
	 * @brief Clears review validation feedback and invalidates dependent state.
	 */
	void ClearReviewValidationFeedback();
	/**
	 * @brief Provides the mark review form dirty interface contract.
	 */
	void MarkReviewFormDirty();
	/**
	 * @brief Provides the maybe resolve unsaved review interface contract.
	 */
	bool MaybeResolveUnsavedReview();
	/**
	 * @brief Saves current review while preserving the previous destination on failure.
	 */
	bool SaveCurrentReview();
	/**
	 * @brief Shows classification map error using the current application state.
	 */
	void ShowClassificationMapError(
		const QString& file_path,
		const QString& reason);
	/**
	 * @brief Shows study area error using the current application state.
	 */
	void ShowStudyAreaError(
		const QString& file_path,
		const QString& reason);

	/**
	 * @brief Shows sample points error using the current application state.
	 */
	void ShowSamplePointsError(
		const QString& file_path,
		const QString& reason);

	/**
	 * @brief Provides the try set raster display data interface contract.
	 */
	bool TrySetRasterDisplayData(
		const sampling::RasterDisplayData& data,
		const QString& source_path);
	
	/**
	 * @brief Provides the try set study area display data interface contract.
	 */
	bool TrySetStudyAreaDisplayData(
		const sampling::StudyAreaDisplayData& data,
		const QString& source_path);

	/**
	 * @brief Handles the layer item changed UI action and updates the affected task state.
	 */
	void HandleLayerItemChanged(
		QTreeWidgetItem* item,
		int column);

	/**
	 * @brief Handles the current layer changed UI action and updates the affected task state.
	 */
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

	// 样本精度评估页。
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
	QWidget* batch_configuration_widget_ = nullptr;
	QComboBox* batch_operation_combo_box_ = nullptr;
	QComboBox* batch_dataset_type_combo_box_ = nullptr;
	QComboBox* batch_source_crs_combo_box_ = nullptr;
	QComboBox* batch_target_crs_combo_box_ = nullptr;
	QComboBox* batch_clip_mode_combo_box_ = nullptr;
	QLineEdit* batch_study_area_line_edit_ = nullptr;
	QLineEdit* batch_output_directory_line_edit_ = nullptr;
	QSpinBox* batch_concurrency_spin_box_ = nullptr;
	QComboBox* batch_raster_content_combo_box_ = nullptr;
	QComboBox* batch_resampling_combo_box_ = nullptr;
	QPushButton* browse_batch_study_area_button_ = nullptr;
	QPushButton* browse_batch_output_directory_button_ = nullptr;
	QLabel* batch_summary_label_ = nullptr;
	QLabel* batch_availability_label_ = nullptr;
	QPushButton* add_batch_task_button_ = nullptr;
	QPushButton* remove_batch_task_button_ = nullptr;
	QPushButton* clear_queued_batch_tasks_button_ = nullptr;
	QPushButton* start_batch_tasks_button_ = nullptr;
	QPushButton* cancel_batch_tasks_button_ = nullptr;
	QPushButton* retry_failed_batch_tasks_button_ = nullptr;
	QPushButton* show_batch_error_button_ = nullptr;

	int next_batch_task_id_ = 1;
	bool is_batch_running_ = false;
	bool batch_cancel_requested_ = false;
	bool close_after_batch_ = false;
	QHash<int, sampling::BatchJobRequest> batch_snapshots_;
	int batch_completed_ = 0;
	int batch_failed_ = 0;
	int batch_cancelled_ = 0;
	std::unique_ptr<sampling::BatchJobRunner> batch_job_runner_;

	// 停靠窗口。
	QDockWidget* layer_dock_widget_ = nullptr;
	QDockWidget* log_dock_widget_ = nullptr;
	QTreeWidget* layer_tree_widget_ = nullptr;
	QTreeWidgetItem* classification_layer_item_ = nullptr;
	QTreeWidgetItem* study_area_layer_item_ = nullptr;
	QTreeWidgetItem* sample_points_layer_item_ = nullptr;

	struct OverlayClassificationLayer {
		QString layer_id;
		QString name;
		sampling::RasterDisplayData display_data;
		bool visible = true;
		QTreeWidgetItem* tree_item = nullptr;
	};
	QVector<OverlayClassificationLayer>
		overlay_classification_layers_;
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

	quint64 sampling_generation_ = 0;
};
