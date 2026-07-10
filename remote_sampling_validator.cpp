#include "stdafx.h"

#include "remote_sampling_validator.h"

#include <QtCore/QString>
#include <QtGui/QKeySequence>
#include <QtWidgets/QAction>
#include <QtWidgets/QDockWidget>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QToolBar>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include "src/core/core_types.h"
#include "src/core/environment_checker.h"
#include "ui_remote_sampling_validator.h"

RemoteSamplingValidator::RemoteSamplingValidator(QWidget* parent)
    : QMainWindow(parent),
      ui_(new Ui::RemoteSamplingValidatorClass()) {
    ui_->setupUi(this);

    setWindowTitle(tr("自动化遥感抽样验证软件"));
    setMinimumSize(1100, 700);
    resize(1440, 900);

    CreateActions();
    CreateCentralArea();
    CreateDockWidgets();
    CreateMenus();
    CreateToolBar();
    InitializeStatusBar();
    CheckCoreEnvironment();
}

RemoteSamplingValidator::~RemoteSamplingValidator() {
    delete ui_;
}

void RemoteSamplingValidator::AppendLog(const QString& message) {
    if (log_text_edit_ == nullptr) {
        return;
    }
    log_text_edit_->appendPlainText(message);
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
        create_action("action_add_study_area", tr("添加研究区"));

    zoom_in_action_ = create_action("action_zoom_in", tr("放大"));
    zoom_out_action_ = create_action("action_zoom_out", tr("缩小"));
    pan_action_ = create_action("action_pan", tr("平移"));
    about_action_ = create_action("action_about", tr("关于"));

    new_task_action_->setShortcut(QKeySequence::New);
    open_task_action_->setShortcut(QKeySequence::Open);
    save_task_action_->setShortcut(QKeySequence::Save);
    exit_action_->setShortcut(QKeySequence::Quit);
    zoom_in_action_->setShortcut(QKeySequence::ZoomIn);
    zoom_out_action_->setShortcut(QKeySequence::ZoomOut);

    connect(exit_action_, &QAction::triggered, this, &QWidget::close);
    connect(new_task_action_, &QAction::triggered, this,
            [this]() { AppendLog(tr("[任务] 已请求新建验证任务。")); });
    connect(open_task_action_, &QAction::triggered, this,
            [this]() { AppendLog(tr("[任务] 已请求打开验证任务。")); });
    connect(save_task_action_, &QAction::triggered, this,
            [this]() { AppendLog(tr("[任务] 已请求保存验证任务。")); });
    connect(add_classification_map_action_, &QAction::triggered, this,
            [this]() { AppendLog(tr("[数据] 已请求添加分类图，后续将接入 RasterReader。")); });
    connect(add_study_area_action_, &QAction::triggered, this,
            [this]() { AppendLog(tr("[数据] 已请求添加研究区，后续将接入 VectorReader。")); });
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

    map_placeholder_label_ =
        new QLabel(tr("地图显示区\n（待接入地图渲染模块）"));
    map_placeholder_label_->setObjectName("map_placeholder_label");
    map_placeholder_label_->setAlignment(Qt::AlignCenter);
    map_placeholder_label_->setFrameShape(QFrame::StyledPanel);
    map_placeholder_label_->setMinimumSize(560, 400);
    map_placeholder_label_->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Expanding);
    map_placeholder_label_->setStyleSheet(
        "QLabel {"
        "  color: #666666;"
        "  background-color: #f5f5f5;"
        "  border: 1px solid #cccccc;"
        "  font-size: 18px;"
        "}");
    main_splitter_->addWidget(map_placeholder_label_);

    task_tab_widget_ = new QTabWidget();
    task_tab_widget_->setObjectName("task_tab_widget");
    task_tab_widget_->setMinimumWidth(500);
    task_tab_widget_->setDocumentMode(true);

    const auto add_placeholder_tab =
        [this](const char* object_name, const QString& tab_title) {
            auto* page = new QWidget(task_tab_widget_);
            page->setObjectName(QString::fromLatin1(object_name));

            auto* page_layout = new QVBoxLayout(page);
            page_layout->setContentsMargins(16, 16, 16, 16);

            auto* placeholder_label =
                new QLabel(tr("%1功能待实现").arg(tab_title), page);
            placeholder_label->setAlignment(Qt::AlignCenter);
            placeholder_label->setStyleSheet(
                "QLabel { color: #777777; font-size: 16px; }");

            page_layout->addWidget(placeholder_label);
            task_tab_widget_->addTab(page, tab_title);
        };

    add_placeholder_tab("task_home_page", tr("任务首页"));
    add_placeholder_tab("data_import_page", tr("数据导入"));
    add_placeholder_tab("sampling_design_page", tr("抽样设计"));
    add_placeholder_tab("sample_confirmation_page", tr("样本确认"));
    add_placeholder_tab("accuracy_evaluation_page", tr("精度评价"));
    add_placeholder_tab("batch_processing_page", tr("批处理"));

    task_tab_widget_->setCurrentIndex(0);
    main_splitter_->addWidget(task_tab_widget_);
    main_splitter_->setStretchFactor(0, 3);
    main_splitter_->setStretchFactor(1, 2);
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

    auto* tools_menu = menuBar()->addMenu(tr("工具(&T)"));
    tools_menu->setObjectName("tools_menu");
    tools_menu->addAction(zoom_in_action_);
    tools_menu->addAction(zoom_out_action_);
    tools_menu->addAction(pan_action_);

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
    tool_bar->addSeparator();
    tool_bar->addAction(zoom_in_action_);
    tool_bar->addAction(zoom_out_action_);
    tool_bar->addAction(pan_action_);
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
           "当前已接入学生B第1-2天底层接口。\n"
           "可用抽样方法示例：%1").arg(method_text));
}
