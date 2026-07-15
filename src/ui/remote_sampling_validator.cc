#include "stdafx.h"

#include "src/ui/remote_sampling_validator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

#include <cpl_conv.h>
#include <cpl_error.h>
#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include <QtCore/QString>
#include <QtGui/QKeySequence>
#include <QtWidgets/QAction>
#include <QtWidgets/QDockWidget>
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

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QStringList>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHeaderView>
#include <QtCore/QSize>
#include <QtGui/QImage>

#include "src/core/core_types.h"
#include "src/core/environment_checker.h"
#include "ui_remote_sampling_validator.h"
#include "src/ui/map_canvas.h"

namespace {

	struct RasterMetadata {
		QString path;
		QString format;
		int width = 0;
		int height = 0;
		int band_count = 0;
		QString data_type;
		QString coordinate_system;
		QString pixel_size;
		QString extent;
		QString no_data;
	};

	struct RasterReadResult {
		bool ok = false;
		QString error_message;
		RasterMetadata metadata;
	};

	struct GdalDatasetCloser {
		void operator()(GDALDataset* dataset) const {
			if (dataset != nullptr) {
				GDALClose(dataset);
			}
		}
	};

	using GdalDatasetPtr = std::unique_ptr<GDALDataset, GdalDatasetCloser>;

	QString FormatNumber(double value) {
		return QString::number(value, 'g', 15);
	}

	QString SummarizeBandValues(const QStringList& values) {
		if (values.isEmpty()) {
			return QStringLiteral("未知");
		}

		const bool all_same = std::all_of(
			values.cbegin(), values.cend(),
			[&values](const QString& value) {
				return value == values.first();
			});

		if (all_same) {
			return values.first();
		}

		QStringList band_values;
		for (int i = 0; i < values.size(); ++i) {
			band_values.append(
				QStringLiteral("波段 %1：%2").arg(i + 1).arg(values.at(i)));
		}
		return band_values.join(QStringLiteral("；"));
	}

	QString GetCoordinateSystemText(const GDALDataset* dataset) {
		const OGRSpatialReference* spatial_reference =
			dataset->GetSpatialRef();

		if (spatial_reference == nullptr || spatial_reference->IsEmpty()) {
			return QStringLiteral("未定义");
		}

		const char* name = spatial_reference->GetName();
		const char* authority_name =
			spatial_reference->GetAuthorityName(nullptr);
		const char* authority_code =
			spatial_reference->GetAuthorityCode(nullptr);

		const QString coordinate_name =
			name == nullptr ? QStringLiteral("未命名坐标系")
			: QString::fromUtf8(name);

		if (authority_name != nullptr && authority_code != nullptr) {
			return QStringLiteral("%1 [%2:%3]")
				.arg(coordinate_name)
				.arg(QString::fromLatin1(authority_name))
				.arg(QString::fromLatin1(authority_code));
		}

		return coordinate_name;
	}

	RasterReadResult ReadRasterMetadata(const QString& file_path) {
		GDALAllRegister();

		// GDAL 在 Windows 下按照 UTF-8 处理路径。
		CPLSetConfigOption("GDAL_FILENAME_IS_UTF8", "YES");
		CPLErrorReset();

		const QString absolute_path =
			QFileInfo(file_path).absoluteFilePath();
		const QByteArray utf8_path = absolute_path.toUtf8();

		auto* raw_dataset = static_cast<GDALDataset*>(
			GDALOpenEx(
				utf8_path.constData(),
				GDAL_OF_RASTER | GDAL_OF_READONLY | GDAL_OF_VERBOSE_ERROR,
				nullptr,
				nullptr,
				nullptr));

		if (raw_dataset == nullptr) {
			const QString gdal_error =
				QString::fromUtf8(CPLGetLastErrorMsg()).trimmed();

			RasterReadResult result;
			result.error_message =
				gdal_error.isEmpty()
				? QStringLiteral("GDAL 无法识别该文件，或文件无法读取。")
				: gdal_error;
			return result;
		}

		GdalDatasetPtr dataset(raw_dataset);

		RasterMetadata metadata;
		metadata.path = QDir::toNativeSeparators(absolute_path);
		metadata.width = dataset->GetRasterXSize();
		metadata.height = dataset->GetRasterYSize();
		metadata.band_count = dataset->GetRasterCount();

		if (metadata.width <= 0 ||
			metadata.height <= 0 ||
			metadata.band_count <= 0) {
			RasterReadResult result;
			result.error_message =
				QStringLiteral("文件中没有有效的栅格尺寸或栅格波段。");
			return result;
		}

		GDALDriver* driver = dataset->GetDriver();
		if (driver == nullptr) {
			metadata.format = QStringLiteral("未知");
		}
		else {
			const char* short_name = driver->GetDescription();
			const char* long_name =
				driver->GetMetadataItem(GDAL_DMD_LONGNAME);

			const QString short_format =
				short_name == nullptr
				? QString()
				: QString::fromLatin1(short_name);
			const QString long_format =
				long_name == nullptr
				? QString()
				: QString::fromUtf8(long_name);

			if (!long_format.isEmpty() &&
				long_format != short_format) {
				metadata.format =
					QStringLiteral("%1 (%2)")
					.arg(long_format)
					.arg(short_format);
			}
			else if (!short_format.isEmpty()) {
				metadata.format = short_format;
			}
			else {
				metadata.format = QStringLiteral("未知");
			}
		}

		QStringList data_types;
		QStringList no_data_values;

		for (int band_index = 1;
			band_index <= metadata.band_count;
			++band_index) {
			GDALRasterBand* band =
				dataset->GetRasterBand(band_index);

			if (band == nullptr) {
				RasterReadResult result;
				result.error_message =
					QStringLiteral("无法读取第 %1 个波段。")
					.arg(band_index);
				return result;
			}

			const char* type_name =
				GDALGetDataTypeName(band->GetRasterDataType());
			data_types.append(
				type_name == nullptr
				? QStringLiteral("未知")
				: QString::fromLatin1(type_name));

			int has_no_data = 0;
			const double no_data_value =
				band->GetNoDataValue(&has_no_data);

			no_data_values.append(
				has_no_data != 0
				? FormatNumber(no_data_value)
				: QStringLiteral("未设置"));
		}

		metadata.data_type = SummarizeBandValues(data_types);
		metadata.no_data = SummarizeBandValues(no_data_values);
		metadata.coordinate_system =
			GetCoordinateSystemText(dataset.get());

		double geo_transform[6] = {};
		if (dataset->GetGeoTransform(geo_transform) == CE_None) {
			const double pixel_width =
				std::hypot(geo_transform[1], geo_transform[4]);
			const double pixel_height =
				std::hypot(geo_transform[2], geo_transform[5]);

			metadata.pixel_size =
				QStringLiteral("%1 × %2")
				.arg(FormatNumber(pixel_width))
				.arg(FormatNumber(pixel_height));

			const double width =
				static_cast<double>(metadata.width);
			const double height =
				static_cast<double>(metadata.height);

			const std::array<std::pair<double, double>, 4>
				raster_corners = { {
					{0.0, 0.0},
					{width, 0.0},
					{0.0, height},
					{width, height},
				} };

			std::array<double, 4> x_coordinates = {};
			std::array<double, 4> y_coordinates = {};

			for (std::size_t i = 0;
				i < raster_corners.size();
				++i) {
				const double column = raster_corners[i].first;
				const double row = raster_corners[i].second;

				x_coordinates[i] =
					geo_transform[0] +
					column * geo_transform[1] +
					row * geo_transform[2];

				y_coordinates[i] =
					geo_transform[3] +
					column * geo_transform[4] +
					row * geo_transform[5];
			}

			const auto x_range = std::minmax_element(
				x_coordinates.cbegin(), x_coordinates.cend());
			const auto y_range = std::minmax_element(
				y_coordinates.cbegin(), y_coordinates.cend());

			metadata.extent =
				QStringLiteral(
					"X[%1, %2]，Y[%3, %4]")
				.arg(FormatNumber(*x_range.first))
				.arg(FormatNumber(*x_range.second))
				.arg(FormatNumber(*y_range.first))
				.arg(FormatNumber(*y_range.second));
		}
		else {
			metadata.pixel_size = QStringLiteral("未定义");
			metadata.extent = QStringLiteral("未定义");
		}

		RasterReadResult result;
		result.ok = true;
		result.metadata = std::move(metadata);
		return result;
	}

}  // namespace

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

void RemoteSamplingValidator::ShowClassificationMapError(
	const QString& file_path,
	const QString& reason) {
	const QString display_path =
		QDir::toNativeSeparators(file_path);

	const QString display_reason =
		reason.trimmed().isEmpty()
		? tr("未知错误。")
		: reason;

	const QString error_message =
		tr("无法加载所选分类图：\n%1\n\n原因：%2")
		.arg(display_path)
		.arg(display_reason);

	QMessageBox::critical(
		this,
		tr("分类图加载失败"),
		error_message);

	AppendLog(
		tr("[数据][错误] 分类图加载失败：%1；原因：%2")
		.arg(display_path)
		.arg(display_reason));

	statusBar()->showMessage(
		tr("分类图加载失败"),
		5000);
}

bool RemoteSamplingValidator::TrySetRasterPreview(
	const QImage& image,
	const QString& source_path) {
	if (map_canvas_ == nullptr) {
		ShowClassificationMapError(
			source_path,
			tr("地图画布尚未初始化。"));
		return false;
	}

	QString preview_error;

	if (!map_canvas_->SetRasterPreview(
		image,
		&preview_error)) {
		ShowClassificationMapError(
			source_path,
			preview_error);
		return false;
	}

	AppendLog(
		tr("[预览] 分类图预览更新成功：%1")
		.arg(QDir::toNativeSeparators(source_path)));

	return true;
}

void RemoteSamplingValidator::HandleAddClassificationMap() {
	QString initial_directory;

	if (!classification_map_path_.isEmpty()) {
		initial_directory =
			QFileInfo(classification_map_path_).absolutePath();
	}

	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择分类图"),
			initial_directory,
			tr("GeoTIFF 文件 (*.tif *.tiff);;"
				"其他 GDAL 支持的栅格文件 (*.*)"));

	// 用户取消时直接退出，不能写日志、弹错误或改变界面。
	if (file_path.isEmpty()) {
		return;
	}

	const RasterReadResult metadata_result =
		ReadRasterMetadata(file_path);

	if (!metadata_result.ok) {
		ShowClassificationMapError(
			file_path,
			metadata_result.error_message);
		return;
	}

	const RasterMetadata& metadata =
		metadata_result.metadata;

	// TODO(student-b): 等 B 提供缩放后的 QImage 后，
	// 必须在更新路径、元数据和图层节点之前调用：
	//
	// if (!TrySetRasterPreview(preview_image, file_path)) {
	//     return;
	// }
	//
	// B 负责从 GeoTIFF 读取像素、颜色表/灰度/RGB 转换
	// 以及大影像降采样；A 只负责接收并显示 QImage。

	// 只有完整读取成功后才更新当前状态。
	classification_map_path_ = metadata.path;

	classification_metadata_tree_widget_->clear();

	const auto add_metadata_row =
		[this](const QString& property,
			const QString& value) {
				auto* item = new QTreeWidgetItem(
					classification_metadata_tree_widget_);
				item->setText(0, property);
				item->setText(1, value);
				item->setToolTip(1, value);
		};

	add_metadata_row(tr("路径"), metadata.path);
	add_metadata_row(tr("格式"), metadata.format);
	add_metadata_row(
		tr("宽"), QString::number(metadata.width));
	add_metadata_row(
		tr("高"), QString::number(metadata.height));
	add_metadata_row(
		tr("波段数"), QString::number(metadata.band_count));
	add_metadata_row(tr("数据类型"), metadata.data_type);
	add_metadata_row(
		tr("坐标系"), metadata.coordinate_system);
	add_metadata_row(tr("像元大小"), metadata.pixel_size);
	add_metadata_row(tr("范围"), metadata.extent);
	add_metadata_row(tr("NoData"), metadata.no_data);

	// 始终复用一个“分类图”节点，避免连续选择产生重复项。
	if (classification_layer_item_ == nullptr) {
		classification_layer_item_ =
			new QTreeWidgetItem(layer_tree_widget_);
	}

	const QString file_name =
		QFileInfo(metadata.path).fileName();

	classification_layer_item_->setText(
		0, tr("分类图：%1").arg(file_name));
	classification_layer_item_->setToolTip(
		0, metadata.path);
	classification_layer_item_->setData(
		0, Qt::UserRole, QStringLiteral("classification_map"));
	classification_layer_item_->setData(
		0, Qt::UserRole + 1, metadata.path);

	layer_tree_widget_->setCurrentItem(
		classification_layer_item_);

	// “数据导入”固定为第 2 个标签页。
	task_tab_widget_->setCurrentIndex(1);

	AppendLog(
		tr("[数据] 分类图元数据加载成功：%1")
		.arg(metadata.path));

	AppendLog(
		tr("[预览] A 侧 MapCanvas 已就绪；"
			"影像预览等待 B 提供缩放后的 QImage。"));

	statusBar()->showMessage(
		tr("分类图元数据加载成功，影像预览待接入"),
		5000);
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
	connect(
		add_classification_map_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::HandleAddClassificationMap);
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

	map_canvas_ = new MapCanvas(main_splitter_);
	map_canvas_->setObjectName("map_canvas");
	main_splitter_->addWidget(map_canvas_);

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
	auto* data_import_page = new QWidget(task_tab_widget_);
	data_import_page->setObjectName("data_import_page");

	auto* data_import_layout =
		new QVBoxLayout(data_import_page);
	data_import_layout->setContentsMargins(16, 16, 16, 16);
	data_import_layout->setSpacing(8);

	auto* classification_title =
		new QLabel(tr("分类图信息"), data_import_page);
	classification_title->setStyleSheet(
		"QLabel { font-size: 16px; font-weight: bold; }");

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

	data_import_layout->addWidget(classification_title);
	data_import_layout->addWidget(
		classification_metadata_tree_widget_);

	task_tab_widget_->addTab(
		data_import_page, tr("数据导入"));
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
