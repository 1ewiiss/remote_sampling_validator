#pragma once

#include <QtCore/QString>
#include <QtWidgets/QMainWindow>
class MapCanvas;

QT_BEGIN_NAMESPACE
class QAction;
class QDockWidget;
class QImage;
class QPlainTextEdit;
class QSplitter;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace Ui {
class RemoteSamplingValidatorClass;
}
QT_END_NAMESPACE

class RemoteSamplingValidator : public QMainWindow {
    Q_OBJECT

public:
    explicit RemoteSamplingValidator(QWidget* parent = nullptr);
    ~RemoteSamplingValidator() override;

private:
    void AppendLog(const QString& message);
    void HandleAddClassificationMap();
    void CheckCoreEnvironment();
    void CreateActions();
    void CreateCentralArea();
    void CreateDockWidgets();
    void CreateMenus();
    void CreateToolBar();
    void InitializeStatusBar();
    void ShowAboutDialog();
    void ShowClassificationMapError(
        const QString& file_path,
        const QString& reason);
    bool TrySetRasterPreview(
        const QImage& image,
        const QString& source_path);

    Ui::RemoteSamplingValidatorClass* ui_ = nullptr;

    // 菜单和工具栏动作。
    QAction* new_task_action_ = nullptr;
    QAction* open_task_action_ = nullptr;
    QAction* save_task_action_ = nullptr;
    QAction* exit_action_ = nullptr;
    QAction* add_classification_map_action_ = nullptr;
    QAction* add_study_area_action_ = nullptr;
    QAction* zoom_in_action_ = nullptr;
    QAction* zoom_out_action_ = nullptr;
    QAction* pan_action_ = nullptr;
    QAction* about_action_ = nullptr;

    // 主页面控件。
    QSplitter* main_splitter_ = nullptr;
    MapCanvas* map_canvas_ = nullptr;
    QTabWidget* task_tab_widget_ = nullptr;
    QTreeWidget* classification_metadata_tree_widget_ = nullptr;

    // 停靠窗口。
    QDockWidget* layer_dock_widget_ = nullptr;
    QDockWidget* log_dock_widget_ = nullptr;
    QTreeWidget* layer_tree_widget_ = nullptr;
    QTreeWidgetItem* classification_layer_item_ = nullptr;
    QPlainTextEdit* log_text_edit_ = nullptr;

    // 当前成功加载的分类图。
    QString classification_map_path_;
};
