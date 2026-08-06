#include "src/ui/remote_sampling_validator.h"
#include "src/ui/map_canvas.h"
#include "ui_remote_sampling_validator.h"
#include "src/ui/ui_theme.h"
#include "src/core/environment_checker.h"

#include <QtGui/QKeySequence>
#include <QtWidgets/QAction>
#include <QtWidgets/QDockWidget>
#include <QtWidgets/QTreeWidgetItem>
#include <QtWidgets/QWidget>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QToolBar>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QVBoxLayout>

void RemoteSamplingValidator::AppendLog(
	const QString& message) {
	if (log_text_edit_ == nullptr) {
		return;
	}

	const QString task_name =
		task_state_.task_name.trimmed().isEmpty()
		? tr("未命名任务")
		: task_state_.task_name;

	log_text_edit_->appendPlainText(
		tr("[%1] %2")
		.arg(
			task_name,
			message));
}

void RemoteSamplingValidator::CheckCoreEnvironment() {
	const sampling::EnvironmentCheckResult result =
		sampling::EnvironmentChecker::Run();
	if (result.ok) {
		AppendLog(tr("[底层] %1").arg(result.message));
		statusBar()->showMessage(tr("底层环境验证通过"));
		return;
	}

	AppendLog(tr("[底层][错误] %1").arg(result.message));
	statusBar()->showMessage(tr("底层环境验证失败"));
}

void RemoteSamplingValidator::CreateActions() {
	const auto create_action =
		[this](const char* object_name, const QString& text) {
		auto* action = new QAction(text, this);
		action->setObjectName(QString::fromLatin1(object_name));
		return action;
		};

	new_task_action_ = create_action("action_new_task", tr("新建任务"));
	open_task_action_ = create_action("action_open_task", tr("打开任务"));
	save_task_action_ = create_action("action_save_task", tr("保存任务"));
	exit_action_ = create_action("action_exit", tr("退出"));

	add_classification_map_action_ =
		create_action("action_add_classification_map", tr("添加分类图"));
	add_study_area_action_ =
		create_action(
			"action_add_study_area",
			tr("添加研究区"));

	import_sample_points_action_ =
		create_action(
			"action_import_sample_points",
			tr("导入样本点"));
	export_sample_points_action_ =
		create_action(
			"action_export_sample_points",
			tr("导出样本 CSV"));
	export_sample_points_action_->setEnabled(false);

	zoom_in_action_ =
		create_action(
			"action_zoom_in",
			tr("放大"));

	zoom_out_action_ =
		create_action(
			"action_zoom_out",
			tr("缩小"));

	pan_action_ =
		create_action(
			"action_pan",
			tr("平移"));

	fit_classification_action_ =
		create_action(
			"action_fit_classification",
			tr("缩放至分类图"));

	fit_study_area_action_ =
		create_action(
			"action_fit_study_area",
			tr("缩放至研究区"));

	about_action_ =
		create_action(
			"action_about",
			tr("关于"));

	// 平移是一个模式，必须允许选中和取消选中。
	pan_action_->setCheckable(true);

	// 没有收到对应显示数据前不能执行范围缩放。
	fit_classification_action_->setEnabled(false);
	fit_study_area_action_->setEnabled(false);

	new_task_action_->setShortcut(QKeySequence::New);
	open_task_action_->setShortcut(QKeySequence::Open);
	save_task_action_->setShortcut(QKeySequence::Save);
	exit_action_->setShortcut(QKeySequence::Quit);
	zoom_in_action_->setShortcut(QKeySequence::ZoomIn);
	zoom_out_action_->setShortcut(QKeySequence::ZoomOut);

	connect(exit_action_, &QAction::triggered, this, &QWidget::close);
	connect(
		new_task_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleNewTask);

	connect(
		open_task_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleOpenTask);

	connect(
		save_task_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleSaveTask);
	connect(
		add_classification_map_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::HandleAddClassificationMap);
	connect(
		add_study_area_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::HandleAddStudyArea);
	connect(
		import_sample_points_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleImportSamplePoints);
	connect(
		export_sample_points_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleExportSamplePoints);
	connect(about_action_, &QAction::triggered,
		this, &RemoteSamplingValidator::ShowAboutDialog);
}

void RemoteSamplingValidator::CreateCentralArea() {
	auto* central_layout = new QHBoxLayout(ui_->centralWidget);
	central_layout->setContentsMargins(0, 0, 0, 0);
	central_layout->setSpacing(0);

	main_splitter_ = new QSplitter(Qt::Horizontal, ui_->centralWidget);
	main_splitter_->setObjectName("main_splitter");
	central_layout->addWidget(main_splitter_);

	map_canvas_ = new MapCanvas(main_splitter_);
	map_canvas_->setObjectName("map_canvas");
	main_splitter_->addWidget(map_canvas_);
	map_canvas_->SetSampleSelectedCallback(
		[this](int sample_index) {
			HandleMapSampleSelected(
				sample_index);
		});

	connect(
		zoom_in_action_,
		&QAction::triggered,
		map_canvas_,
		&MapCanvas::ZoomIn);

	connect(
		zoom_out_action_,
		&QAction::triggered,
		map_canvas_,
		&MapCanvas::ZoomOut);

	connect(
		pan_action_,
		&QAction::toggled,
		map_canvas_,
		&MapCanvas::SetPanEnabled);

	connect(
		fit_classification_action_,
		&QAction::triggered,
		this,
		[this]() {
			if (map_canvas_ == nullptr) {
				return;
			}

			map_canvas_->FitToLayer(
				MapLayerType::kClassificationMap);
		});

	connect(
		fit_study_area_action_,
		&QAction::triggered,
		this,
		[this]() {
			if (map_canvas_ == nullptr) {
				return;
			}

			map_canvas_->FitToLayer(
				MapLayerType::kStudyArea);
		});

	task_tab_widget_ = new QTabWidget();
	task_tab_widget_->setObjectName("task_tab_widget");
	task_tab_widget_->setMinimumWidth(500);
	task_tab_widget_->setDocumentMode(true);

	auto* task_home_page = new QWidget(task_tab_widget_);
	task_home_page->setObjectName("task_home_page");

	auto* task_home_layout =
		new QVBoxLayout(task_home_page);
	task_home_layout->setContentsMargins(24, 24, 24, 24);
	task_home_layout->setSpacing(16);

	auto* task_home_title_label =
		new QLabel(
			tr("自动化遥感抽样验证"),
			task_home_page);
	UiTheme::SetTextRole(
		task_home_title_label,
		UiTheme::TextRole::kPageTitle);

	auto* task_home_flow_label =
		new QLabel(
			tr("推荐操作流程\n\n"
				"1. 在“数据导入”中加载分类图和研究区。\n"
				"2. 在“抽样设计”中选择方法并生成样本。\n"
				"3. 在“样本确认”中填写真实类别和质量信息。\n"
				"4. 在“精度评价”中生成并导出精度报告。\n"
				"5. 保存工程并重新打开，检查任务状态是否完整恢复。\n"
				"6. 需要处理多个研究区时使用“批处理”。"),
			task_home_page);
	task_home_flow_label->setWordWrap(true);
	task_home_flow_label->setTextInteractionFlags(
		Qt::TextSelectableByMouse);
	UiTheme::SetSurfaceRole(
		task_home_flow_label,
		UiTheme::SurfaceRole::kAlternate);

	auto* task_home_tip_label =
		new QLabel(
			tr("提示：文件读取、抽样或导出失败时，软件会保留上一次成功结果，"
				"详细原因可在日志窗口查看。"),
			task_home_page);
	task_home_tip_label->setWordWrap(true);
	UiTheme::SetTextRole(
		task_home_tip_label,
		UiTheme::TextRole::kSecondary);

	task_home_layout->addWidget(task_home_title_label);
	task_home_layout->addWidget(task_home_flow_label);
	task_home_layout->addWidget(task_home_tip_label);
	task_home_layout->addStretch();

	task_tab_widget_->addTab(
		task_home_page,
		tr("任务首页"));
	auto* data_import_page = new QWidget(task_tab_widget_);
	data_import_page->setObjectName("data_import_page");

	auto* data_import_layout =
		new QVBoxLayout(data_import_page);
	data_import_layout->setContentsMargins(16, 16, 16, 16);
	data_import_layout->setSpacing(8);

	auto* classification_title =
		new QLabel(tr("分类图信息"), data_import_page);
	UiTheme::SetTextRole(
		classification_title,
		UiTheme::TextRole::kSectionTitle);

	classification_metadata_tree_widget_ =
		new QTreeWidget(data_import_page);
	classification_metadata_tree_widget_->setObjectName(
		"classification_metadata_tree_widget");
	classification_metadata_tree_widget_->setColumnCount(2);
	classification_metadata_tree_widget_->setHeaderLabels(
		QStringList() << tr("属性") << tr("值"));
	classification_metadata_tree_widget_->setRootIsDecorated(false);
	classification_metadata_tree_widget_->setAlternatingRowColors(true);
	classification_metadata_tree_widget_->header()->setSectionResizeMode(
		0, QHeaderView::ResizeToContents);
	classification_metadata_tree_widget_->header()->setSectionResizeMode(
		1, QHeaderView::Stretch);

	auto* initial_item =
		new QTreeWidgetItem(classification_metadata_tree_widget_);
	initial_item->setText(0, tr("状态"));
	initial_item->setText(1, tr("尚未加载分类图"));

	auto* study_area_title =
		new QLabel(tr("研究区信息"), data_import_page);

	UiTheme::SetTextRole(
		study_area_title,
		UiTheme::TextRole::kSectionTitle);

	study_area_metadata_tree_widget_ =
		new QTreeWidget(data_import_page);

	study_area_metadata_tree_widget_->setObjectName(
		"study_area_metadata_tree_widget");

	study_area_metadata_tree_widget_->setColumnCount(2);

	study_area_metadata_tree_widget_->setHeaderLabels(
		QStringList() << tr("属性") << tr("值"));

	study_area_metadata_tree_widget_->setRootIsDecorated(false);

	study_area_metadata_tree_widget_->setAlternatingRowColors(true);

	study_area_metadata_tree_widget_->header()->setSectionResizeMode(
		0,
		QHeaderView::ResizeToContents);

	study_area_metadata_tree_widget_->header()->setSectionResizeMode(
		1,
		QHeaderView::Stretch);

	auto* study_area_initial_item =
		new QTreeWidgetItem(
			study_area_metadata_tree_widget_);

	study_area_initial_item->setText(
		0,
		tr("状态"));

	study_area_initial_item->setText(
		1,
		tr("尚未加载研究区"));

	auto* sample_title =
		new QLabel(
			tr("样本点信息"),
			data_import_page);

	UiTheme::SetTextRole(
		sample_title,
		UiTheme::TextRole::kSectionTitle);

	sample_metadata_tree_widget_ =
		new QTreeWidget(
			data_import_page);

	sample_metadata_tree_widget_->
		setObjectName(
			"sample_metadata_tree_widget");

	sample_metadata_tree_widget_->
		setColumnCount(2);

	sample_metadata_tree_widget_->
		setHeaderLabels(
			QStringList()
			<< tr("属性")
			<< tr("值"));

	sample_metadata_tree_widget_->
		setRootIsDecorated(false);

	sample_metadata_tree_widget_->
		setAlternatingRowColors(true);

	sample_metadata_tree_widget_->
		header()->setSectionResizeMode(
			0,
			QHeaderView::ResizeToContents);

	sample_metadata_tree_widget_->
		header()->setSectionResizeMode(
			1,
			QHeaderView::Stretch);

	auto* sample_initial_item =
		new QTreeWidgetItem(
			sample_metadata_tree_widget_);

	sample_initial_item->setText(
		0,
		tr("状态"));

	sample_initial_item->setText(
		1,
		tr("尚未导入样本点"));

	data_import_layout->addWidget(
		classification_title);

	data_import_layout->addWidget(
		classification_metadata_tree_widget_);

	data_import_layout->addWidget(
		study_area_title);

	data_import_layout->addWidget(
		study_area_metadata_tree_widget_);

	data_import_layout->addWidget(
		sample_title);

	data_import_layout->addWidget(
		sample_metadata_tree_widget_);

	data_import_layout->setStretchFactor(
		classification_metadata_tree_widget_,
		1);

	data_import_layout->setStretchFactor(
		study_area_metadata_tree_widget_,
		1);

	data_import_layout->setStretchFactor(
		sample_metadata_tree_widget_,
		1);

	data_import_page_index_ =
		task_tab_widget_->addTab(
			data_import_page,
			tr("数据导入"));
	CreateSamplingDesignPage();
	CreateSampleConfirmationPage();
	CreateAccuracyEvaluationPage();
	CreateBatchProcessingPage();

	task_tab_widget_->setCurrentIndex(0);

	connect(
		task_tab_widget_,
		&QTabWidget::currentChanged,
		this,
		[this](int index) {
			if (is_restoring_state_) {
				return;
			}

			task_state_.current_page_index =
				index;

			MarkDirty();
		});

	main_splitter_->addWidget(task_tab_widget_);
	main_splitter_->setStretchFactor(0, 1);
	main_splitter_->setStretchFactor(1, 3);
	main_splitter_->setSizes({ 320, 900 });
}

void RemoteSamplingValidator::CreateDockWidgets() {
	layer_dock_widget_ = new QDockWidget(tr("图层列表"), this);
	layer_dock_widget_->setObjectName("layer_dock_widget");
	layer_dock_widget_->setAllowedAreas(
		Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
	layer_dock_widget_->setMinimumWidth(220);

	auto* layer_contents = new QWidget(layer_dock_widget_);
	auto* layer_layout = new QVBoxLayout(layer_contents);
	layer_layout->setContentsMargins(4, 4, 4, 4);

	layer_tree_widget_ = new QTreeWidget(layer_contents);
	layer_tree_widget_->setObjectName("layer_tree_widget");
	layer_tree_widget_->setHeaderLabel(tr("图层"));

	layer_tree_widget_->setSelectionMode(
		QAbstractItemView::SingleSelection);

	connect(
		layer_tree_widget_,
		&QTreeWidget::itemChanged,
		this,
		&RemoteSamplingValidator::
		HandleLayerItemChanged);

	connect(
		layer_tree_widget_,
		&QTreeWidget::currentItemChanged,
		this,
		&RemoteSamplingValidator::
		HandleCurrentLayerChanged);

	layer_layout->addWidget(layer_tree_widget_);
	layer_dock_widget_->setWidget(layer_contents);
	addDockWidget(Qt::LeftDockWidgetArea, layer_dock_widget_);

	log_dock_widget_ = new QDockWidget(tr("日志"), this);
	log_dock_widget_->setObjectName("log_dock_widget");
	log_dock_widget_->setAllowedAreas(
		Qt::BottomDockWidgetArea | Qt::TopDockWidgetArea);
	log_dock_widget_->setMinimumHeight(140);

	auto* log_contents = new QWidget(log_dock_widget_);
	auto* log_layout = new QVBoxLayout(log_contents);
	log_layout->setContentsMargins(4, 4, 4, 4);

	log_text_edit_ = new QPlainTextEdit(log_contents);
	log_text_edit_->setObjectName("log_text_edit");
	log_text_edit_->setReadOnly(true);
	log_text_edit_->setUndoRedoEnabled(false);
	log_text_edit_->setMaximumBlockCount(2000);
	log_text_edit_->setPlaceholderText(tr("运行日志将在此显示"));

	log_layout->addWidget(log_text_edit_);
	log_dock_widget_->setWidget(log_contents);
	addDockWidget(Qt::BottomDockWidgetArea, log_dock_widget_);

	AppendLog(tr("[系统] 主界面初始化完成。"));
}

void RemoteSamplingValidator::CreateMenus() {
	auto* file_menu = menuBar()->addMenu(tr("文件(&F)"));
	file_menu->setObjectName("file_menu");
	file_menu->addAction(new_task_action_);
	file_menu->addAction(open_task_action_);
	file_menu->addAction(save_task_action_);
	file_menu->addSeparator();
	file_menu->addAction(exit_action_);

	auto* data_menu = menuBar()->addMenu(tr("数据(&D)"));
	data_menu->setObjectName("data_menu");
	data_menu->addAction(add_classification_map_action_);
	data_menu->addAction(add_study_area_action_);
	data_menu->addAction(import_sample_points_action_);
	data_menu->addAction(export_sample_points_action_);

	auto* view_menu = menuBar()->addMenu(tr("视图(&V)"));
	view_menu->setObjectName("view_menu");

	QAction* layer_view_action = layer_dock_widget_->toggleViewAction();
	layer_view_action->setObjectName("action_toggle_layer_dock");
	layer_view_action->setText(tr("图层列表"));

	QAction* log_view_action = log_dock_widget_->toggleViewAction();
	log_view_action->setObjectName("action_toggle_log_dock");
	log_view_action->setText(tr("日志窗口"));

	view_menu->addAction(layer_view_action);
	view_menu->addAction(log_view_action);

	auto* tools_menu =
		menuBar()->addMenu(tr("工具(&T)"));

	tools_menu->setObjectName("tools_menu");

	tools_menu->addAction(zoom_in_action_);
	tools_menu->addAction(zoom_out_action_);
	tools_menu->addAction(pan_action_);
	tools_menu->addSeparator();
	tools_menu->addAction(
		fit_classification_action_);
	tools_menu->addAction(
		fit_study_area_action_);

	auto* help_menu = menuBar()->addMenu(tr("帮助(&H)"));
	help_menu->setObjectName("help_menu");
	help_menu->addAction(about_action_);
}

void RemoteSamplingValidator::CreateToolBar() {
	QToolBar* tool_bar = ui_->mainToolBar;
	tool_bar->setObjectName("main_tool_bar");
	tool_bar->setWindowTitle(tr("主工具栏"));
	tool_bar->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea);
	tool_bar->setMovable(true);
	tool_bar->setToolButtonStyle(Qt::ToolButtonTextOnly);

	tool_bar->clear();
	tool_bar->addAction(new_task_action_);
	tool_bar->addAction(open_task_action_);
	tool_bar->addAction(save_task_action_);
	tool_bar->addSeparator();
	tool_bar->addAction(add_classification_map_action_);
	tool_bar->addAction(add_study_area_action_);
	tool_bar->addAction(import_sample_points_action_);
	tool_bar->addAction(export_sample_points_action_);
	tool_bar->addSeparator();
	tool_bar->addAction(zoom_in_action_);
	tool_bar->addAction(zoom_out_action_);
	tool_bar->addAction(pan_action_);
	tool_bar->addSeparator();
	tool_bar->addAction(
		fit_classification_action_);
	tool_bar->addAction(
		fit_study_area_action_);
}

void RemoteSamplingValidator::InitializeStatusBar() {
	statusBar()->setObjectName("status_bar");
	statusBar()->showMessage(tr("就绪"));
}

void RemoteSamplingValidator::ShowAboutDialog() {
	const QString method_text =
		sampling::SamplingMethodToString(
			sampling::SamplingMethod::kSimpleRandom);
	QMessageBox::about(
		this,
		tr("关于"),
		tr("自动化遥感抽样验证软件\n\n"
			"当前已接入学生B第1-21天底层接口。\n"
			"可用抽样方法示例：%1").arg(method_text));
}