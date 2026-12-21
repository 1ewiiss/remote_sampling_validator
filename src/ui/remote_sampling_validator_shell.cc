#include "src/ui/remote_sampling_validator.h"
#include "src/ui/map_canvas.h"
#include "ui_remote_sampling_validator.h"
#include "src/ui/ui_theme.h"
#include "src/core/environment_checker.h"
#include "src/ui/remote_sampling_validator_internal.h"

#include <QtCore/QSignalBlocker>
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
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QToolBar>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QStyle>
#include <QtCore/QList>
#include <QtCore/QStringList>
#include <QtGui/QIcon>
#include <QtGui/QKeySequence>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QPalette>
#include <QtGui/QFontDatabase>
#include <QtGui/QTextBlockFormat>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocument>

namespace {

	class LayerTreeWidget final
		: public QTreeWidget {
	public:
		explicit LayerTreeWidget(
			const QString& empty_text,
			QWidget* parent = nullptr)
			: QTreeWidget(parent),
			empty_text_(empty_text) {}

	protected:
		void paintEvent(
			QPaintEvent* event) override {
			QTreeWidget::paintEvent(event);

			if (topLevelItemCount() > 0) {
				return;
			}

			QPainter painter(viewport());

			painter.setRenderHint(
				QPainter::TextAntialiasing,
				true);

			painter.setPen(
				palette().color(
					QPalette::Disabled,
					QPalette::Text));

			painter.drawText(
				viewport()->rect().adjusted(
					16,
					16,
					-16,
					-16),
				Qt::AlignCenter |
				Qt::TextWordWrap,
				empty_text_);
		}

	private:
		QString empty_text_;
	};

}  // namespace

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

void RemoteSamplingValidator::RefreshTaskHomePage() {
	if (task_home_task_label_ == nullptr ||
		task_home_status_tree_widget_ == nullptr ||
		task_home_next_step_label_ == nullptr ||
		task_home_primary_button_ == nullptr) {
		return;
	}

	const bool classification_ready =
		!task_state_.classification_map_path.isEmpty();

	const bool study_area_ready =
		!task_state_.study_area_path.isEmpty();

	const bool samples_ready =
		!task_state_.samples.isEmpty();

	const bool accuracy_report_ready =
		task_state_.has_valid_accuracy_report;

	const bool has_old_report =
		!task_state_.accuracy_report.class_list.isEmpty() ||
		task_state_.accuracy_report.total_samples > 0;

	int pending_sample_count = 0;
	int eligible_sample_count = 0;

	for (const sampling::Sample& sample :
		task_state_.samples) {
		if (sample.review_status ==
			sampling::ReviewStatus::kPending) {
			++pending_sample_count;
		}

		if (remote_sampling_validator_internal::
			IsSampleEligibleForAccuracy(sample)) {
			++eligible_sample_count;
		}
	}

	task_home_task_label_->setText(
		has_active_task_
		? tr("当前任务：%1").arg(task_state_.task_name)
		: tr("当前没有活动任务"));

	task_home_status_tree_widget_->clear();

	const auto add_status_row =
		[this](
			const QString& resource_name,
			const QString& status_text,
			QStyle::StandardPixmap icon_type) {
				auto* item =
					new QTreeWidgetItem(
						task_home_status_tree_widget_);

				item->setText(0, resource_name);
				item->setText(1, status_text);
				item->setIcon(
					0,
					style()->standardIcon(icon_type));
		};

	if (!has_active_task_) {
		add_status_row(
			tr("分类图"),
			tr("等待创建任务"),
			QStyle::SP_MessageBoxInformation);
		add_status_row(
			tr("研究区"),
			tr("等待创建任务"),
			QStyle::SP_MessageBoxInformation);
		add_status_row(
			tr("样本点"),
			tr("等待创建任务"),
			QStyle::SP_MessageBoxInformation);
		add_status_row(
			tr("样本精度报告"),
			tr("等待创建任务"),
			QStyle::SP_MessageBoxInformation);
	}
	else {
		add_status_row(
			tr("分类图"),
			classification_ready
			? tr("已就绪")
			: tr("待加载"),
			classification_ready
			? QStyle::SP_DialogApplyButton
			: QStyle::SP_MessageBoxInformation);

		add_status_row(
			tr("研究区"),
			study_area_ready
			? tr("已就绪")
			: tr("待加载"),
			study_area_ready
			? QStyle::SP_DialogApplyButton
			: QStyle::SP_MessageBoxInformation);

		add_status_row(
			tr("样本点"),
			samples_ready
			? tr("已就绪，共 %1 个；精度有效 %2 个；待确认 %3 个")
			.arg(task_state_.samples.size())
			.arg(eligible_sample_count)
			.arg(pending_sample_count)
			: tr("待生成或导入"),
			samples_ready
			? QStyle::SP_DialogApplyButton
			: QStyle::SP_MessageBoxInformation);

		QString report_status = tr("待生成");
		QStyle::StandardPixmap report_icon =
			QStyle::SP_MessageBoxInformation;

		if (accuracy_report_ready) {
			report_status = tr("已就绪");
			report_icon = QStyle::SP_DialogApplyButton;
		}
		else if (has_old_report) {
			report_status = tr("已有旧报告，需要重新生成");
			report_icon = QStyle::SP_MessageBoxWarning;
		}

		add_status_row(
			tr("样本精度报告"),
			report_status,
			report_icon);
	}

	UiTheme::SetFeedbackState(
		task_home_next_step_label_,
		UiTheme::FeedbackState::kNone);

	if (!has_active_task_) {
		task_home_next_step_label_->setText(
			tr("新建任务后，可加载分类图和研究区进行样本精度评估，或按 Ctrl+7 进入土地覆盖精度评估。"));
		task_home_primary_button_->setText(
			tr("新建任务"));
		return;
	}

	if (!classification_ready) {
		task_home_next_step_label_->setText(
			tr("土地覆盖精度评估请先选择分类图，填写年份和 GEE 项目 ID。"));
		task_home_primary_button_->setText(
			tr("添加分类图"));
		return;
	}

	if (!study_area_ready) {
		task_home_next_step_label_->setText(
			tr("下一步：加载研究区，限定抽样和样本精度评估的空间范围。"));
		task_home_primary_button_->setText(
			tr("添加研究区"));
		return;
	}

	if (!samples_ready) {
		task_home_next_step_label_->setText(
			tr("下一步：前往抽样设计生成样本，"
				"也可以通过数据菜单导入已有样本。"));
		task_home_primary_button_->setText(
			tr("开始抽样设计"));
		return;
	}

	if (pending_sample_count > 0) {
		task_home_next_step_label_->setText(
			accuracy_report_ready
			? tr("下一步：仍有 %1 个样本待确认。"
				"当前报告仅覆盖已确认的有效样本；"
				"继续确认后需要重新生成报告。")
			.arg(pending_sample_count)
			: tr("下一步：继续确认剩余 %1 个样本。")
			.arg(pending_sample_count));

		task_home_primary_button_->setText(
			tr("继续样本确认"));
		return;
	}

	if (!accuracy_report_ready &&
		eligible_sample_count <= 0) {
		task_home_next_step_label_->setText(
			tr("当前没有符合评估条件的样本。"
				"请检查真实类别、质量等级和分类值。"));

		task_home_primary_button_->setText(
			tr("检查样本确认"));
		return;
	}

	if (!accuracy_report_ready) {
		task_home_next_step_label_->setText(
			tr("下一步：已有 %1 个精度有效样本，请生成样本精度报告。")
			.arg(eligible_sample_count));

		task_home_primary_button_->setText(
			tr("前往样本精度评估"));
		return;
	}

	task_home_next_step_label_->setText(
		tr("任务完整：分类图、研究区、样本点和样本精度报告均已就绪。"));

	UiTheme::SetFeedbackState(
		task_home_next_step_label_,
		UiTheme::FeedbackState::kSuccess);

	task_home_primary_button_->setText(
		tr("查看样本精度报告"));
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
	open_task_action_ = create_action("action_open_task", tr("打开工程"));
	save_task_action_ = create_action("action_save_task", tr("保存工程"));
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

	convert_vector_file_action_ =
		create_action(
			"action_convert_vector_file",
			tr("转换矢量坐标系"));

	convert_raster_file_action_ =
		create_action(
			"action_convert_raster_file",
			tr("转换栅格坐标系"));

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

	const auto set_action_help =
		[this](QAction* action, const QString& description) {
		if (action == nullptr) {
			return;
		}

		action->setStatusTip(description);

		const QString shortcut_text =
			action->shortcut().toString(
				QKeySequence::NativeText);

		action->setToolTip(
			shortcut_text.isEmpty()
			? tr("%1\n快捷键：无").arg(description)
			: tr("%1\n快捷键：%2")
			.arg(description, shortcut_text));
		};

	set_action_help(
		new_task_action_,
		tr("创建新的抽样验证任务"));
	set_action_help(
		open_task_action_,
		tr("打开已有抽样验证任务"));
	set_action_help(
		save_task_action_,
		tr("保存当前任务"));
	set_action_help(
		exit_action_,
		tr("退出应用程序"));

	set_action_help(
		add_classification_map_action_,
		tr("加载分类栅格数据"));
	set_action_help(
		add_study_area_action_,
		tr("加载研究区矢量数据"));
	set_action_help(
		import_sample_points_action_,
		tr("导入已有样本点"));
	set_action_help(
		export_sample_points_action_,
		tr("将当前样本点导出为 CSV"));

	set_action_help(
		zoom_in_action_,
		tr("放大地图"));
	set_action_help(
		zoom_out_action_,
		tr("缩小地图"));
	set_action_help(
		pan_action_,
		tr("启用或关闭地图平移模式"));
	set_action_help(
		fit_classification_action_,
		tr("显示分类图完整范围"));
	set_action_help(
		fit_study_area_action_,
		tr("显示研究区完整范围"));
	set_action_help(
		about_action_,
		tr("查看软件信息"));

	// 只缩短工具栏显示文字，菜单中的完整 Action 文本保持不变。
	add_classification_map_action_->setIconText(tr("分类图"));
	add_study_area_action_->setIconText(tr("研究区"));
	import_sample_points_action_->setIconText(tr("导入样本"));
	zoom_in_action_->setIconText(tr("放大"));
	zoom_out_action_->setIconText(tr("缩小"));
	pan_action_->setIconText(tr("平移"));
	fit_classification_action_->setIconText(tr("分类图全图"));
	fit_study_area_action_->setIconText(tr("研究区全图"));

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
	connect(
		convert_vector_file_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleConvertVectorFile);

	connect(
		convert_raster_file_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleConvertRasterFile);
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
	main_splitter_->setChildrenCollapsible(false);
	main_splitter_->setOpaqueResize(true);
	main_splitter_->setHandleWidth(6);
	main_splitter_->setAccessibleName(
		tr("地图与任务工作区分隔器"));

	auto* map_stack = new QStackedWidget(main_splitter_);
	map_stack->setObjectName("map_workspace");
	main_splitter_->addWidget(map_stack);
	map_canvas_ = new MapCanvas(map_stack);
	map_canvas_->setObjectName("map_canvas");
	map_stack->addWidget(map_canvas_);
	auto* seed47_map = new MapCanvas(map_stack);
	seed47_map->setObjectName("seed47_map_canvas");
	seed47_map->setAccessibleName(tr("土地覆盖精度评估地图"));
	seed47_map->setAccessibleDescription(
		tr("在右侧选择分类图，填写年份、GEE 项目 ID 和图例，点击“生成评估样点”后在此查看样点。"));
	map_stack->addWidget(seed47_map);
	map_canvas_->setAccessibleName(tr("地图工作区"));
	map_canvas_->SetSampleSelectedCallback(
		[this](int sample_index) {
			HandleMapSampleSelected(
				sample_index);
		});

	const auto active_map = [map_stack] {
		return static_cast<MapCanvas*>(map_stack->currentWidget());
	};
	connect(zoom_in_action_, &QAction::triggered, map_stack,
		[active_map] { active_map()->ZoomIn(); });
	connect(zoom_out_action_, &QAction::triggered, map_stack,
		[active_map] { active_map()->ZoomOut(); });
	connect(pan_action_, &QAction::toggled, map_stack,
		[active_map](bool enabled) { active_map()->SetPanEnabled(enabled); });
	const auto refresh_map_actions = [this, active_map] {
		const auto* map = active_map();
		fit_classification_action_->setEnabled(map->HasLayer(MapLayerType::kClassificationMap));
		fit_study_area_action_->setEnabled(map->HasLayer(MapLayerType::kStudyArea));
		const QSignalBlocker blocker(pan_action_);
		pan_action_->setChecked(map->dragMode() == QGraphicsView::ScrollHandDrag);
	};
	map_canvas_->SetLayersChangedCallback(refresh_map_actions);
	seed47_map->SetLayersChangedCallback(refresh_map_actions);
	connect(map_stack, &QStackedWidget::currentChanged, this, refresh_map_actions);
	refresh_map_actions();
	connect(fit_classification_action_, &QAction::triggered, map_stack,
		[active_map] { active_map()->FitToLayer(MapLayerType::kClassificationMap); });
	connect(fit_study_area_action_, &QAction::triggered, map_stack,
		[active_map] { active_map()->FitToLayer(MapLayerType::kStudyArea); });

	task_tab_widget_ = new QTabWidget();
	task_tab_widget_->setObjectName("task_tab_widget");
	task_tab_widget_->setMinimumWidth(340);
	task_tab_widget_->setDocumentMode(true);
	task_tab_widget_->setTabPosition(QTabWidget::North);
	task_tab_widget_->setAccessibleName(tr("任务工作流"));

	QTabBar* const task_tab_bar = task_tab_widget_->tabBar();
	task_tab_bar->setExpanding(false);
	task_tab_bar->setMovable(false);
	task_tab_bar->setUsesScrollButtons(true);
	task_tab_bar->setElideMode(Qt::ElideNone);
	task_tab_bar->setFocusPolicy(Qt::StrongFocus);
	task_tab_bar->setAccessibleName(tr("任务步骤"));

	auto* task_home_page =
		new QWidget(task_tab_widget_);
	task_home_page->setObjectName("task_home_page");

	auto* task_home_layout =
		new QVBoxLayout(task_home_page);
	task_home_layout->setContentsMargins(16, 16, 16, 16);
	task_home_layout->setSpacing(10);

	auto* task_home_title_label =
		new QLabel(
			tr("遥感抽样验证任务"),
			task_home_page);

	UiTheme::SetTextRole(
		task_home_title_label,
		UiTheme::TextRole::kPageTitle);

	task_home_task_label_ =
		new QLabel(task_home_page);
	task_home_task_label_->setObjectName(
		"task_home_task_label");

	UiTheme::SetTextRole(
		task_home_task_label_,
		UiTheme::TextRole::kSecondary);

	auto* workflow_title_label =
		new QLabel(
			tr("工作流程与独立工具"),
			task_home_page);

	UiTheme::SetTextRole(
		workflow_title_label,
		UiTheme::TextRole::kSectionTitle);

	auto* workflow_tree_widget =
		new QTreeWidget(task_home_page);
	workflow_tree_widget->setObjectName(
		"task_home_workflow_tree_widget");
	workflow_tree_widget->setAccessibleName(
		tr("任务工作流程"));
	workflow_tree_widget->setColumnCount(2);
	workflow_tree_widget->setHeaderLabels(
		QStringList()
		<< tr("步骤")
		<< tr("工作内容"));
	workflow_tree_widget->setRootIsDecorated(false);
	workflow_tree_widget->setAlternatingRowColors(true);
	workflow_tree_widget->setUniformRowHeights(true);
	workflow_tree_widget->setEditTriggers(
		QAbstractItemView::NoEditTriggers);
	workflow_tree_widget->setSelectionMode(
		QAbstractItemView::SingleSelection);
	workflow_tree_widget->setTextElideMode(
		Qt::ElideRight);
	workflow_tree_widget->header()->setSectionResizeMode(
		0,
		QHeaderView::ResizeToContents);
	workflow_tree_widget->header()->setSectionResizeMode(
		1,
		QHeaderView::Stretch);

	const QStringList workflow_steps = {
		tr("01｜数据导入"),
		tr("02｜抽样设计"),
		tr("03｜样本确认"),
		tr("04｜样本精度评估"),
		tr("批处理"),
		tr("土地覆盖精度评估"),
	};

	const QStringList workflow_descriptions = {
		tr("加载分类图、研究区或已有样本"),
		tr("选择抽样方法并生成样本"),
		tr("填写真实类别和质量信息"),
		tr("用已确认样本生成报告"),
		tr("批量处理多个文件"),
		tr("选择分类图，使用 GEE 获取光谱并抽样"),
	};

	for (int index = 0;
		index < workflow_steps.size();
		++index) {
		auto* item =
			new QTreeWidgetItem(
				workflow_tree_widget);

		item->setText(
			0,
			workflow_steps.at(index));
		item->setText(
			1,
			workflow_descriptions.at(index));
		item->setToolTip(0, workflow_steps.at(index));
		item->setToolTip(1, workflow_descriptions.at(index));
	}

	auto* task_status_title_label =
		new QLabel(
			tr("样本精度评估进度"),
			task_home_page);

	UiTheme::SetTextRole(
		task_status_title_label,
		UiTheme::TextRole::kSectionTitle);

	task_home_status_tree_widget_ =
		new QTreeWidget(task_home_page);
	task_home_status_tree_widget_->setObjectName(
		"task_home_status_tree_widget");
	task_home_status_tree_widget_->setAccessibleName(
		tr("样本精度评估进度"));
	task_home_status_tree_widget_->setColumnCount(2);
	task_home_status_tree_widget_->setHeaderLabels(
		QStringList()
		<< tr("资源")
		<< tr("状态"));
	task_home_status_tree_widget_->setRootIsDecorated(false);
	task_home_status_tree_widget_->setAlternatingRowColors(true);
	task_home_status_tree_widget_->setUniformRowHeights(true);
	task_home_status_tree_widget_->setEditTriggers(
		QAbstractItemView::NoEditTriggers);
	task_home_status_tree_widget_->setSelectionMode(
		QAbstractItemView::SingleSelection);
	task_home_status_tree_widget_->setTextElideMode(
		Qt::ElideRight);
	task_home_status_tree_widget_->header()->setSectionResizeMode(
		0,
		QHeaderView::ResizeToContents);
	task_home_status_tree_widget_->header()->setSectionResizeMode(
		1,
		QHeaderView::Stretch);

	task_home_next_step_label_ =
		new QLabel(task_home_page);
	task_home_next_step_label_->setObjectName(
		"task_home_next_step_label");
	task_home_next_step_label_->setWordWrap(true);

	UiTheme::SetSurfaceRole(
		task_home_next_step_label_,
		UiTheme::SurfaceRole::kAlternate);

	task_home_primary_button_ =
		new QPushButton(task_home_page);
	task_home_primary_button_->setObjectName(
		"task_home_primary_button");

	UiTheme::SetControlRole(
		task_home_primary_button_,
		UiTheme::ControlRole::kPrimary);

	connect(
		task_home_primary_button_,
		&QPushButton::clicked,
		this,
		[this]() {
			if (!has_active_task_) {
				new_task_action_->trigger();
				return;
			}

			if (task_state_
				.classification_map_path
				.isEmpty()) {
				add_classification_map_action_->
					trigger();
				return;
			}

			if (task_state_.study_area_path.isEmpty()) {
				add_study_area_action_->trigger();
				return;
			}

			if (task_state_.samples.isEmpty()) {
				if (sampling_design_page_index_ >= 0) {
					task_tab_widget_->setCurrentIndex(
						sampling_design_page_index_);
				}
				return;
			}

			for (const sampling::Sample& sample :
				task_state_.samples) {
				if (sample.review_status ==
					sampling::ReviewStatus::kPending) {
					if (sample_confirmation_page_index_ >= 0) {
						task_tab_widget_->setCurrentIndex(
							sample_confirmation_page_index_);
					}
					return;
				}
			}

			if (task_state_.has_valid_accuracy_report) {
				if (accuracy_evaluation_page_index_ >= 0) {
					task_tab_widget_->setCurrentIndex(
						accuracy_evaluation_page_index_);
				}
				return;
			}

			const auto accuracy_selection =
				remote_sampling_validator_internal::
				SelectSamplesForAccuracy(task_state_.samples);

			if (accuracy_selection.eligible_samples.isEmpty()) {
				if (sample_confirmation_page_index_ >= 0) {
					task_tab_widget_->setCurrentIndex(
						sample_confirmation_page_index_);
				}
				return;
			}

			if (accuracy_evaluation_page_index_ >= 0) {
				task_tab_widget_->setCurrentIndex(
					accuracy_evaluation_page_index_);
			}
		});

	task_home_layout->addWidget(task_home_title_label);
	task_home_layout->addWidget(task_home_task_label_);
	task_home_layout->addWidget(workflow_title_label);
	task_home_layout->addWidget(
		workflow_tree_widget,
		5);
	task_home_layout->addWidget(task_status_title_label);
	task_home_layout->addWidget(
		task_home_status_tree_widget_,
		4);
	task_home_layout->addWidget(
		task_home_next_step_label_);
	task_home_layout->addWidget(
		task_home_primary_button_,
		0,
		Qt::AlignRight);

	QWidget::setTabOrder(
		workflow_tree_widget,
		task_home_status_tree_widget_);

	QWidget::setTabOrder(
		task_home_status_tree_widget_,
		task_home_primary_button_);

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

	const auto configure_metadata_tree =
		[this](
			QTreeWidget* tree_widget,
			const QString& accessible_name,
			const QString& empty_message) {
				tree_widget->setAccessibleName(
					accessible_name);
				tree_widget->setColumnCount(2);
				tree_widget->setHeaderLabels(
					QStringList()
					<< tr("属性")
					<< tr("值"));
				tree_widget->setRootIsDecorated(false);
				tree_widget->setAlternatingRowColors(true);
				tree_widget->setUniformRowHeights(true);
				tree_widget->setAllColumnsShowFocus(true);
				tree_widget->setEditTriggers(
					QAbstractItemView::NoEditTriggers);
				tree_widget->setSelectionMode(
					QAbstractItemView::SingleSelection);
				tree_widget->setTextElideMode(
					Qt::ElideMiddle);
				tree_widget->setHorizontalScrollBarPolicy(
					Qt::ScrollBarAlwaysOff);

				tree_widget->header()->setSectionResizeMode(
					0,
					QHeaderView::ResizeToContents);
				tree_widget->header()->setSectionResizeMode(
					1,
					QHeaderView::Stretch);

				SetMetadataTreeEmptyState(
					tree_widget,
					empty_message);
		};

	classification_metadata_tree_widget_ =
		new QTreeWidget(data_import_page);
	classification_metadata_tree_widget_->setObjectName(
		"classification_metadata_tree_widget");

	configure_metadata_tree(
		classification_metadata_tree_widget_,
		tr("分类图元数据"),
		tr("未加载。请点击工具栏“分类图”，"
			"或使用“数据 > 添加分类图”。"));

	auto* study_area_title =
		new QLabel(tr("研究区信息"), data_import_page);

	UiTheme::SetTextRole(
		study_area_title,
		UiTheme::TextRole::kSectionTitle);

	study_area_metadata_tree_widget_ =
		new QTreeWidget(data_import_page);
	study_area_metadata_tree_widget_->setObjectName(
		"study_area_metadata_tree_widget");

	configure_metadata_tree(
		study_area_metadata_tree_widget_,
		tr("研究区元数据"),
		tr("未加载。请先加载分类图，"
			"再点击工具栏“研究区”。"));

	auto* sample_title =
		new QLabel(
			tr("样本点信息"),
			data_import_page);

	UiTheme::SetTextRole(
		sample_title,
		UiTheme::TextRole::kSectionTitle);

	sample_metadata_tree_widget_ =
		new QTreeWidget(data_import_page);
	sample_metadata_tree_widget_->setObjectName(
		"sample_metadata_tree_widget");

	configure_metadata_tree(
		sample_metadata_tree_widget_,
		tr("样本点元数据"),
		tr("未导入。可在“抽样设计”中生成样本，"
			"或使用“数据 > 导入样本点”。"));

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

	QWidget::setTabOrder(
		classification_metadata_tree_widget_,
		study_area_metadata_tree_widget_);

	QWidget::setTabOrder(
		study_area_metadata_tree_widget_,
		sample_metadata_tree_widget_);

	data_import_page_index_ =
		task_tab_widget_->addTab(
			data_import_page,
			tr("数据导入"));
	CreateSamplingDesignPage();
	CreateSampleConfirmationPage();
	CreateAccuracyEvaluationPage();
	CreateBatchProcessingPage();
	const int seed47_index = CreateSeed47Page(seed47_map);
	for (int index = 0; index < task_tab_widget_->count(); ++index) {
		if (index != seed47_index) {
			task_tab_widget_->setTabVisible(index, false);
		}
	}
	task_tab_bar->hide();

	RefreshTaskHomePage();

	const QStringList workflow_tab_tool_tips = {
		tr("任务首页：查看推荐流程和当前任务提示"),
		tr("数据导入：加载分类图、研究区和已有样本"),
		tr("抽样设计：设置抽样方法并生成样本"),
		tr("样本确认：填写真实类别和质量信息"),
		tr("样本精度评估：根据已确认的样本计算精度并导出报告"),
		tr("批处理：添加多个输入文件并按配置批量处理"),
		tr("土地覆盖精度评估：使用 GEE 获取光谱并生成样点，导入解译结果后计算面积加权精度"),
	};

	int shortcut_index = 0;
	for (int index = 0;
		index < task_tab_widget_->count();
		++index) {
		if (!task_tab_widget_->isTabVisible(index)) {
			continue;
		}
		++shortcut_index;
		const QKeySequence switch_tab_shortcut(
			QStringLiteral("Ctrl+%1")
			.arg(shortcut_index));

		auto* switch_tab_action =
			new QAction(this);

		switch_tab_action->setObjectName(
			QStringLiteral(
				"action_switch_to_workflow_tab_%1")
			.arg(shortcut_index));

		switch_tab_action->setText(
			tr("切换到“%1”")
			.arg(
				task_tab_widget_->tabText(index)));

		switch_tab_action->setShortcut(
			switch_tab_shortcut);

		switch_tab_action->setShortcutContext(
			Qt::WindowShortcut);

		const QString shortcut_text =
			switch_tab_shortcut.toString(
				QKeySequence::NativeText);

		switch_tab_action->setStatusTip(
			tr("切换到“%1”")
			.arg(
				task_tab_widget_->tabText(index)));

		switch_tab_action->setToolTip(
			tr("切换到“%1”\n快捷键：%2")
			.arg(
				task_tab_widget_->tabText(index),
				shortcut_text));

		addAction(switch_tab_action);

		connect(
			switch_tab_action,
			&QAction::triggered,
			this,
			[this, index]() {
				task_tab_widget_->setCurrentIndex(
					index);
			});

		task_tab_widget_->setTabToolTip(
			index,
			tr("%1\n快捷键：%2")
			.arg(
				index < workflow_tab_tool_tips.size()
					? workflow_tab_tool_tips.at(index)
					: tr("切换页面"),
				shortcut_text));
	}

	task_tab_widget_->setCurrentIndex(seed47_index);
	map_stack->setCurrentWidget(seed47_map);

	connect(
		task_tab_widget_,
		&QTabWidget::currentChanged,
		this,
		[this, map_stack, seed47_map, seed47_index](int index) {
			const bool is_seed47 = index == seed47_index;
			map_stack->setCurrentWidget(is_seed47 ? seed47_map : map_canvas_);
			if (is_seed47 || is_restoring_state_ || task_state_.current_page_index == index) {
				return;
			}

			// Save the last page with the next explicit save. Navigation alone is not an edit.
			task_state_.current_page_index = index;
		});

	main_splitter_->addWidget(task_tab_widget_);
	main_splitter_->setStretchFactor(0, 5);
	// Reserve room for all workflow names while allowing a narrower pane on small screens.
	main_splitter_->setStretchFactor(1, 0);
	task_tab_bar->ensurePolished();
	main_splitter_->setSizes({ 800, task_tab_bar->sizeHint().width() + 8 });
}

void RemoteSamplingValidator::CreateDockWidgets() {
	layer_dock_widget_ = new QDockWidget(tr("图层列表"), this);
	layer_dock_widget_->setObjectName("layer_dock_widget");
	layer_dock_widget_->setAllowedAreas(
		Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
	layer_dock_widget_->setMinimumWidth(160);

	auto* layer_contents = new QWidget(layer_dock_widget_);
	auto* layer_layout = new QVBoxLayout(layer_contents);
	layer_layout->setContentsMargins(4, 4, 4, 4);

	layer_tree_widget_ =
		new LayerTreeWidget(
			tr("样本精度评估暂无图层\n"
				"土地覆盖精度评估的样点直接显示在地图上。"),
			layer_contents);

	layer_tree_widget_->setObjectName(
		"layer_tree_widget");

	layer_tree_widget_->setAccessibleName(
		tr("图层列表"));

	layer_tree_widget_->setColumnCount(2);

	layer_tree_widget_->setHeaderLabels(
		QStringList()
		<< tr("图层")
		<< tr("状态"));

	layer_tree_widget_->setRootIsDecorated(false);
	layer_tree_widget_->setUniformRowHeights(true);
	layer_tree_widget_->setAllColumnsShowFocus(true);
	layer_tree_widget_->setTextElideMode(
		Qt::ElideRight);

	layer_tree_widget_->
		setHorizontalScrollBarPolicy(
			Qt::ScrollBarAlwaysOff);

	layer_tree_widget_->setEditTriggers(
		QAbstractItemView::NoEditTriggers);

	layer_tree_widget_->setSelectionMode(
		QAbstractItemView::SingleSelection);

	layer_tree_widget_->header()->
		setSectionResizeMode(
			0,
			QHeaderView::Stretch);

	layer_tree_widget_->header()->
		setSectionResizeMode(
			1,
			QHeaderView::ResizeToContents);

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
	log_dock_widget_->setMinimumHeight(96);

	auto* log_contents = new QWidget(log_dock_widget_);
	auto* log_layout = new QVBoxLayout(log_contents);
	log_layout->setContentsMargins(4, 4, 4, 4);

	log_text_edit_ =
		new QPlainTextEdit(log_contents);

	log_text_edit_->setObjectName(
		"log_text_edit");

	log_text_edit_->setAccessibleName(
		tr("运行日志"));

	log_text_edit_->setReadOnly(true);
	log_text_edit_->setUndoRedoEnabled(false);

	// 保持原最大日志行数不变。
	log_text_edit_->setMaximumBlockCount(2000);

	log_text_edit_->setPlaceholderText(
		tr("运行日志将在此显示"));

	QFont log_font =
		QFontDatabase::systemFont(
			QFontDatabase::FixedFont);

	log_font.setPixelSize(12);
	log_font.setStyleHint(
		QFont::Monospace);

	log_text_edit_->setFont(log_font);

	// 此时日志文档仍为空，后续 appendPlainText()
	// 会继承这里设置的块行距。
	QTextCursor log_cursor(
		log_text_edit_->document());

	log_cursor.select(
		QTextCursor::Document);

	QTextBlockFormat log_block_format;

	log_block_format.setLineHeight(
		125.0,
		QTextBlockFormat::ProportionalHeight);

	log_cursor.mergeBlockFormat(
		log_block_format);

	log_layout->addWidget(log_text_edit_);
	log_dock_widget_->setWidget(log_contents);
	addDockWidget(Qt::BottomDockWidgetArea, log_dock_widget_);
	resizeDocks(
		{ layer_dock_widget_ },
		{ 180 },
		Qt::Horizontal);
	resizeDocks(
		{ log_dock_widget_ },
		{ 120 },
		Qt::Vertical);

	// 日志仍持续记录，通过“视图 > 日志窗口”随时打开。
	layer_dock_widget_->hide();
	log_dock_widget_->hide();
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
	data_menu->addSeparator();
	data_menu->addAction(export_sample_points_action_);
	data_menu->addSeparator();
	data_menu->addAction(convert_vector_file_action_);
	data_menu->addAction(convert_raster_file_action_);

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
	QToolBar* const tool_bar = ui_->mainToolBar;
	tool_bar->setWindowTitle(tr("主工具栏"));
	tool_bar->setAccessibleName(tr("主工具栏"));
	tool_bar->setAllowedAreas(Qt::TopToolBarArea);
	tool_bar->setMovable(false);
	tool_bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
	tool_bar->setStyleSheet(QStringLiteral(
		"QToolBar { background-color: #1f3347; border: none; min-height: 46px; spacing: 4px; }"
		"QToolBar::separator { background-color: #46627a; width: 1px; margin: 7px 5px; }"
		"QToolBar QToolButton { color: #ffffff; background-color: transparent; border: none;"
		" border-radius: 3px; padding: 5px 9px; }"
		"QToolBar QToolButton:hover { background-color: #2d4a61; }"
		"QToolBar QToolButton:checked { background-color: #3a607e; border: 1px solid #8eb0c8; }"));

	tool_bar->clear();

	auto* title = new QLabel(tr("RSV  土地覆盖精度评估"), tool_bar);
	title->setObjectName("main_header_title");
	title->setStyleSheet(QStringLiteral(
		"color: #ffffff; font-size: 18px; font-weight: 600; padding: 0 10px;"));
	tool_bar->addWidget(title);
	auto* spacer = new QWidget(tool_bar);
	spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	tool_bar->addWidget(spacer);

	// 保留工程打开与保存；首次启动自动建立任务。
	tool_bar->addAction(open_task_action_);
	tool_bar->addAction(save_task_action_);

	tool_bar->addSeparator();

	// 地图浏览操作。
	tool_bar->addAction(zoom_in_action_);
	tool_bar->addAction(zoom_out_action_);
	tool_bar->addAction(pan_action_);

	tool_bar->addSeparator();

	// 地图范围操作。
	tool_bar->addAction(fit_classification_action_);
}

void RemoteSamplingValidator::InitializeStatusBar() {
	statusBar()->setAccessibleName(tr("应用状态"));
	statusBar()->setSizeGripEnabled(false);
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
