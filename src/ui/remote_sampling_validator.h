#pragma once

#include "src/core/map_display_types.h"

#include <QtCore/QString>
#include <QtCore/QtGlobal>
#include <QtWidgets/QMainWindow>
class MapCanvas;

QT_BEGIN_NAMESPACE
class QAction;
class QDockWidget;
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

signals:
	void StudyAreaLoadRequested(const QString& file_path);

public slots:
	void ApplyRasterDisplayData(
		const QString& file_path,
		const sampling::RasterDisplayData& data);

	void ApplyStudyAreaDisplayData(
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

private:
	void AppendLog(const QString& message);
	void HandleAddClassificationMap();
	void HandleAddStudyArea();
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
	void ShowStudyAreaError(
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
	QAction* zoom_in_action_ = nullptr;
	QAction* zoom_out_action_ = nullptr;
	QAction* pan_action_ = nullptr;
	QAction* fit_classification_action_ = nullptr;
	QAction* fit_study_area_action_ = nullptr;
	QAction* about_action_ = nullptr;

	// 主页面控件。
	QSplitter* main_splitter_ = nullptr;
	MapCanvas* map_canvas_ = nullptr;
	QTabWidget* task_tab_widget_ = nullptr;
	QTreeWidget* classification_metadata_tree_widget_ = nullptr;
	QTreeWidget* study_area_metadata_tree_widget_ = nullptr;

	// 停靠窗口。
	QDockWidget* layer_dock_widget_ = nullptr;
	QDockWidget* log_dock_widget_ = nullptr;
	QTreeWidget* layer_tree_widget_ = nullptr;
	QTreeWidgetItem* classification_layer_item_ = nullptr;
	QTreeWidgetItem* study_area_layer_item_ = nullptr;
	QPlainTextEdit* log_text_edit_ = nullptr;

	// 当前成功加载的分类图。
	QString classification_map_path_;

	// 当前成功加载的研究区。
	QString study_area_path_;
};
