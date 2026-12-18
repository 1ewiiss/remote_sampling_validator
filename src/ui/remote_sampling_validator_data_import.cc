#include "src/ui/remote_sampling_validator.h"
#include "src/ui/remote_sampling_validator_internal.h"
#include "src/ui/map_canvas.h"

#include "src/core/raster_reader.h"
#include "src/core/sample_io.h"
#include "src/core/vector_reader.h"
#include "src/core/crs_service.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QAction>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QTreeWidgetItem>
#include <QtWidgets/QStyle>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLineEdit>
#include <QtGui/QFont>
#include <QtGui/QIcon>

using remote_sampling_validator_internal::FormatExtent;
using remote_sampling_validator_internal::SelectCsvExportPath;
using remote_sampling_validator_internal::ValidateImportedSamples;

namespace {

	bool IsUnsupportedRasterCodec(
		const QString& file_path,
		QString* message) {
		if (message == nullptr) {
			return false;
		}

		const QString suffix =
			QFileInfo(file_path).suffix().toLower();

		if (suffix == QStringLiteral("ecw") ||
			suffix == QStringLiteral("sid")) {
			*message = QStringLiteral(
				"当前 GDAL 环境未包含 ECW/MrSID 专有 SDK，"
				"暂不支持该格式，请转换为 GeoTIFF 后重试。");
			return true;
		}

		if (suffix == QStringLiteral("hdf") ||
			suffix == QStringLiteral("h4")) {
			*message = QStringLiteral(
				"当前 GDAL 环境未包含 HDF4 驱动，"
				"暂不支持该格式，请转换为 GeoTIFF 或 HDF5 后重试。");
			return true;
		}

		return false;
	}

	QTreeWidgetItem* AddMetadataRow(
		QTreeWidget* tree_widget,
		const QString& property,
		const QString& value,
		bool primary,
		const QIcon& icon = QIcon()) {
		if (tree_widget == nullptr) {
			return nullptr;
		}

		auto* item =
			new QTreeWidgetItem(tree_widget);

		item->setText(0, property);
		item->setText(1, value);
		item->setToolTip(1, value);

		if (!icon.isNull()) {
			item->setIcon(0, icon);
		}

		if (primary) {
			QFont property_font = item->font(0);
			property_font.setWeight(QFont::DemiBold);

			QFont value_font = item->font(1);
			value_font.setWeight(QFont::DemiBold);

			item->setFont(0, property_font);
			item->setFont(1, value_font);
		}

		return item;
	}
	bool ConfirmDataReplacement(
		QWidget* parent,
		const QString& title,
		const QString& message) {
		const QMessageBox::StandardButton answer =
			QMessageBox::warning(
				parent,
				title,
				message,
				QMessageBox::Yes | QMessageBox::No,
				QMessageBox::No);

		return answer == QMessageBox::Yes;
	}
	QString CrsAuthorityText(
		const sampling::CrsInfo& info) {
		if (info.authority.isEmpty() ||
			info.code.isEmpty()) {
			return QObject::tr("未识别");
		}

		return QStringLiteral("%1:%2")
			.arg(info.authority, info.code);
	}

	QString CrsTypeText(
		const sampling::CrsInfo& info) {
		if (info.is_geographic) {
			return QObject::tr("地理坐标系");
		}

		if (info.is_projected) {
			return QObject::tr("投影坐标系");
		}

		return QObject::tr("其他/未知");
	}

	QString CrsSummaryText(
		const QString& title,
		const sampling::CrsInfo& info) {
		return QObject::tr(
			"%1\n"
			"  名称：%2\n"
			"  标识：%3\n"
			"  类型：%4\n"
			"  Datum：%5\n"
			"  Ellipsoid：%6\n"
			"  单位：%7（换算系数 %8）\n"
			"  轴顺序：%9")
			.arg(
				title,
				info.name.isEmpty()
				? QObject::tr("未命名")
				: info.name,
				CrsAuthorityText(info),
				CrsTypeText(info),
				info.datum.isEmpty()
				? QObject::tr("未识别")
				: info.datum,
				info.ellipsoid.isEmpty()
				? QObject::tr("未识别")
				: info.ellipsoid,
				info.unit_name.isEmpty()
				? QObject::tr("未识别")
				: info.unit_name,
				QString::number(
					info.unit_to_si_factor,
					'g',
					15),
				info.axis_order);
	}

	bool ConfirmCrsValidation(
		QWidget* parent,
		const QString& title,
		const sampling::CrsValidationResult& result,
		bool show_intersection = true) {
		QString summary =
			CrsSummaryText(
				QObject::tr("源 CRS"),
				result.source);

		summary += QStringLiteral("\n\n");

		summary +=
			CrsSummaryText(
				QObject::tr("目标 CRS"),
				result.target);

		summary += QObject::tr(
			"\n\n比较结果：%1")
			.arg(
				sampling::CrsService::
				RelationToString(result.relation));

		if (result.extent_checked) {
			summary += QObject::tr(
				"\n转换后范围：X[%1, %2]，Y[%3, %4]")
				.arg(
					QString::number(
						result.transformed_extent.min_x,
						'g',
						15),
					QString::number(
						result.transformed_extent.max_x,
						'g',
						15),
					QString::number(
						result.transformed_extent.min_y,
						'g',
						15),
					QString::number(
						result.transformed_extent.max_y,
						'g',
						15));
		}

		if (show_intersection &&
			result.extent_checked) {
			summary += QObject::tr(
				"\n与分类栅格相交：%1")
				.arg(
					result.intersects_target
					? QObject::tr("是")
					: QObject::tr("否"));
		}

		if (!result.warnings.isEmpty()) {
			summary += QObject::tr(
				"\n\n警告：\n%1")
				.arg(
					result.warnings.join(
						QStringLiteral("\n")));
		}

		QMessageBox message_box(parent);
		message_box.setWindowTitle(title);
		message_box.setIcon(
			result.warnings.isEmpty()
			? QMessageBox::Information
			: QMessageBox::Warning);
		message_box.setText(summary);
		message_box.setDetailedText(
			QObject::tr(
				"源 CRS 规范化 WKT：\n%1\n\n"
				"目标 CRS 规范化 WKT：\n%2")
			.arg(
				result.source.normalized_wkt,
				result.target.normalized_wkt));
		message_box.setStandardButtons(
			QMessageBox::Ok |
			QMessageBox::Cancel);
		message_box.setDefaultButton(
			QMessageBox::Ok);

		return message_box.exec() ==
			QMessageBox::Ok;
	}
}  // namespace

void RemoteSamplingValidator::SetMetadataTreeEmptyState(
	QTreeWidget* tree_widget,
	const QString& message) {
	if (tree_widget == nullptr) {
		return;
	}

	tree_widget->clear();

	AddMetadataRow(
		tree_widget,
		tr("状态"),
		message,
		true,
		style()->standardIcon(
			QStyle::SP_MessageBoxInformation));
}

void RemoteSamplingValidator::ShowClassificationMapError(
    const QString& file_path,
    const QString& reason) {
	const QString display_path =
		file_path.trimmed().isEmpty()
		? tr("未提供路径")
		: QDir::toNativeSeparators(file_path);

    const QString display_reason =
        reason.trimmed().isEmpty()
        ? tr("未知错误。")
        : reason;

	const QString error_message =
		tr("无法加载所选分类图：\n%1\n\n"
			"原因：%2\n\n"
			"恢复建议：确认文件存在、格式受 GDAL 支持且未被占用，"
			"然后重新选择。现有任务数据不会被提交替换。")
        .arg(display_path)
        .arg(display_reason);

	QMessageBox::warning(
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

bool RemoteSamplingValidator::TrySetRasterDisplayData(
    const sampling::RasterDisplayData& data,
    const QString& source_path) {
    if (map_canvas_ == nullptr) {
        ShowClassificationMapError(
            source_path,
            tr("地图画布尚未初始化。"));
        return false;
    }

    QString display_error;

    if (!map_canvas_->SetRasterLayer(
        data,
        &display_error)) {
        ShowClassificationMapError(
            source_path,
            display_error);
        return false;
    }

    AppendLog(
        tr("[地图] 分类图显示数据更新成功：%1")
        .arg(QDir::toNativeSeparators(
            source_path)));

    return true;
}

bool RemoteSamplingValidator::TrySetStudyAreaDisplayData(
    const sampling::StudyAreaDisplayData& data,
    const QString& source_path) {
    if (map_canvas_ == nullptr) {
        ShowStudyAreaError(
            source_path,
            tr("地图画布尚未初始化。"));
        return false;
    }

    QString display_error;

    if (!map_canvas_->SetStudyAreaLayer(
        data,
        &display_error)) {
        ShowStudyAreaError(
            source_path,
            display_error);
        return false;
    }

    AppendLog(
        tr("[地图] 研究区显示数据更新成功：%1")
        .arg(QDir::toNativeSeparators(
            source_path)));

    return true;
}

bool RemoteSamplingValidator::ApplyRasterDisplayData(
    const QString& file_path,
    const sampling::RasterDisplayData& data) {
    return TrySetRasterDisplayData(
        data,
        file_path);
}

bool RemoteSamplingValidator::ApplyStudyAreaDisplayData(
    const QString& file_path,
    const sampling::StudyAreaDisplayData& data) {
    return TrySetStudyAreaDisplayData(
        data,
        file_path);
}

void RemoteSamplingValidator::ShowStudyAreaError(
    const QString& file_path,
    const QString& reason) {
    const QString display_path =
        file_path.trimmed().isEmpty()
        ? tr("未提供路径")
        : QDir::toNativeSeparators(file_path);

    const QString display_reason =
        reason.trimmed().isEmpty()
        ? tr("未知错误。")
        : reason;

	const QString error_message =
		tr("无法加载所选研究区：\n%1\n\n"
			"原因：%2\n\n"
			"恢复建议：确认分类图已经加载，研究区包含有效的 "
			"Polygon 或 MultiPolygon，并且坐标系可以转换，"
			"然后重新选择。现有研究区保持不变。")
		.arg(display_path)
		.arg(display_reason);

	QMessageBox::warning(
        this,
        tr("研究区加载失败"),
        error_message);

    AppendLog(
        tr("[研究区][错误] 加载失败：%1；原因：%2")
        .arg(display_path)
        .arg(display_reason));

    statusBar()->showMessage(
        tr("研究区加载失败"),
        5000);
}

void RemoteSamplingValidator::
ShowSamplePointsError(
    const QString& file_path,
    const QString& reason) {
    const QString display_path =
        file_path.trimmed().isEmpty()
        ? tr("未提供路径")
        : QDir::toNativeSeparators(
            file_path);

    const QString display_reason =
        reason.trimmed().isEmpty()
        ? tr("未知错误。")
        : reason;

	const QString error_message =
		tr("无法导入样本点：\n%1\n\n"
			"原因：%2\n\n"
			"恢复建议：确认分类图已经加载、样本字段格式正确且"
			"坐标系可以转换，然后重新导入。现有样本保持不变。")
		.arg(
			display_path,
			display_reason);

	QMessageBox::warning(
		this,
		tr("样本点导入失败"),
		error_message);

	AppendLog(
		tr("[样本][错误] 导入失败：%1；原因：%2")
		.arg(
			display_path,
			display_reason));

    statusBar()->showMessage(
        tr("样本点导入失败"),
        5000);
}

void RemoteSamplingValidator::ApplyStudyAreaLoadResult(
	const QString& file_path,
	bool ok,
	const QString& error_message,
	const QString& geometry_type,
	qint64 feature_count,
	const QString& coordinate_system,
	const QString& extent) {
	if (!ok) {
		ShowStudyAreaError(
			file_path,
			error_message);
		return;
	}

	if (file_path.trimmed().isEmpty()) {
		ShowStudyAreaError(
			file_path,
			tr("研究区读取接口没有返回文件路径。"));
		return;
	}

	if (feature_count <= 0) {
		ShowStudyAreaError(
			file_path,
			tr("研究区中没有有效要素。"));
		return;
	}

	if (study_area_metadata_tree_widget_ == nullptr ||
		layer_tree_widget_ == nullptr) {
		ShowStudyAreaError(
			file_path,
			tr("研究区界面尚未初始化。"));
		return;
	}

	const QString absolute_path =
		QFileInfo(file_path).absoluteFilePath();

	const QString display_path =
		QDir::toNativeSeparators(absolute_path);

	const QString display_geometry_type =
		geometry_type.trimmed().isEmpty()
		? tr("未知")
		: geometry_type;

	const QString display_coordinate_system =
		coordinate_system.trimmed().isEmpty()
		? tr("未定义")
		: coordinate_system;

	const QString display_extent =
		extent.trimmed().isEmpty()
		? tr("未定义")
		: extent;

	// 所有检查都通过以后，才开始更新正式界面状态。
	task_state_.study_area_path =
		absolute_path;

	study_area_metadata_tree_widget_->clear();

	const QString file_name =
		QFileInfo(absolute_path).fileName();

	AddMetadataRow(
		study_area_metadata_tree_widget_,
		tr("状态"),
		tr("已加载"),
		true,
		style()->standardIcon(
			QStyle::SP_DialogApplyButton));

	AddMetadataRow(
		study_area_metadata_tree_widget_,
		tr("文件名"),
		file_name,
		true);

	AddMetadataRow(
		study_area_metadata_tree_widget_,
		tr("坐标系"),
		display_coordinate_system,
		true);

	AddMetadataRow(
		study_area_metadata_tree_widget_,
		tr("空间范围"),
		display_extent,
		true);

	AddMetadataRow(
		study_area_metadata_tree_widget_,
		tr("要素数量"),
		QString::number(feature_count),
		true);

	AddMetadataRow(
		study_area_metadata_tree_widget_,
		tr("几何类型"),
		display_geometry_type,
		false);

	AddMetadataRow(
		study_area_metadata_tree_widget_,
		tr("完整路径"),
		display_path,
		false);

	// 节点只创建一次；后续加载只更新内容。
	{
		QSignalBlocker blocker(
			layer_tree_widget_);

		if (study_area_layer_item_ == nullptr) {
			study_area_layer_item_ =
				new QTreeWidgetItem();

			study_area_layer_item_->setFlags(
				study_area_layer_item_->flags() |
				Qt::ItemIsUserCheckable |
				Qt::ItemIsSelectable |
				Qt::ItemIsEnabled);

			study_area_layer_item_->setCheckState(
				0,
				Qt::Checked);

			// 如果分类图尚未加载，先位于 0；
			// 分类图以后插入 0 时会自动把研究区推到 1。
			const int insertion_index =
				classification_layer_item_ == nullptr
				? 0
				: 1;

			layer_tree_widget_->insertTopLevelItem(
				insertion_index,
				study_area_layer_item_);
		}

		const QString file_name =
			QFileInfo(absolute_path).fileName();

		study_area_layer_item_->setText(
			0,
			tr("研究区：%1").arg(file_name));

		study_area_layer_item_->setText(
			1,
			tr("已加载"));

		study_area_layer_item_->setIcon(
			1,
			style()->standardIcon(
				QStyle::SP_DialogApplyButton));

		study_area_layer_item_->setToolTip(
			1,
			tr("研究区图层已成功加载"));

		study_area_layer_item_->setToolTip(
			0,
			display_path);

		study_area_layer_item_->setData(
			0,
			Qt::UserRole,
			QStringLiteral("study_area"));

		study_area_layer_item_->setData(
			0,
			Qt::UserRole + 1,
			absolute_path);

		study_area_layer_item_->setData(
			0,
			Qt::UserRole + 2,
			display_geometry_type);
	}

	// 必须放在 QSignalBlocker 作用域外，
	// 让 currentItemChanged 信号正常更新当前操作图层。
	layer_tree_widget_->setCurrentItem(
		study_area_layer_item_);

	if (data_import_page_index_ >= 0) {
		task_tab_widget_->setCurrentIndex(
			data_import_page_index_);
	}

	if (coordinate_system.trimmed().isEmpty()) {
		AppendLog(
			tr("[研究区][警告] 研究区没有坐标系：%1")
			.arg(display_path));
	}

	if (extent.trimmed().isEmpty()) {
		AppendLog(
			tr("[研究区][警告] 研究区空间范围未定义：%1")
			.arg(display_path));
	}

	AppendLog(
		tr("[研究区] 加载成功：%1；"
			"几何类型：%2；要素数量：%3")
		.arg(display_path)
		.arg(display_geometry_type)
		.arg(feature_count));

	statusBar()->showMessage(
		tr("研究区加载成功"),
		5000);

	// 研究区变化会影响分层统计，也可能影响可用群统计。
	InvalidateStratumPlan();
	InvalidateClusterInfo();
	RefreshSamplingDesign();

	MarkDirty();
}

void RemoteSamplingValidator::
HandleAddClassificationMap() {
	if (is_sampling_busy_) return;
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("批处理正在使用当前分类图，"
				"请等待队列结束后再替换分类图。"));

		return;
	}

	QString initial_directory;

	if (!task_state_.classification_map_path.isEmpty()) {
		initial_directory =
			QFileInfo(task_state_.classification_map_path)
			.absolutePath();
	}

	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择分类图"),
			initial_directory,
			tr("栅格数据 (*.tif *.tiff *.jp2 *.h5 *.hdf5 "
				"*.img *.dat *.ntf *.nitf *.bmp *.gif *.png "
				"*.jpg *.jpeg);;"
				"所有文件 (*.*)"));

	// 用户取消时不改变现有状态。
	if (file_path.isEmpty()) {
		return;
	}

	QString unsupported_message;
	if (IsUnsupportedRasterCodec(
		file_path, &unsupported_message)) {
		QMessageBox::information(
			this,
			tr("暂不支持该格式"),
			unsupported_message);
		return;
	}

	LoadClassificationMap(file_path);
}

bool RemoteSamplingValidator::
LoadClassificationMap(
	const QString& file_path) {
	if (is_sampling_busy_) return false;
	const QString absolute_path =
		QFileInfo(file_path).absoluteFilePath();

	auto candidate_reader =
		std::make_unique<
		sampling::RasterReader>();

	const sampling::OperationResult
		open_result =
		candidate_reader->Open(
			absolute_path);

	if (!open_result.ok) {
		ShowClassificationMapError(
			absolute_path,
			open_result.message);
		return false;
	}

	const sampling::RasterInfo&
		raster_info =
		candidate_reader->info();

	const sampling::RasterDisplayData&
		display_data =
		candidate_reader->
		display_data();

	const bool has_dependent_data =
		!task_state_.study_area_path.isEmpty() ||
		!task_state_.samples.isEmpty() ||
		!task_state_.review_records.isEmpty() ||
		task_state_.has_valid_accuracy_report ||
		!task_state_.accuracy_report.class_list.isEmpty() ||
		task_state_.accuracy_report.total_samples > 0 ||
		!task_state_.report_path.isEmpty();

	if (!is_restoring_state_ &&
		has_dependent_data &&
		!ConfirmDataReplacement(
			this,
			tr("替换分类图"),
			tr("成功替换分类图后，将清除当前研究区、"
				"%1 个样本、%2 条确认历史和已有精度报告。\n\n"
				"该操作无法撤销。建议先保存当前任务。\n\n"
				"是否继续？")
			.arg(task_state_.samples.size())
			.arg(task_state_.review_records.size()))) {
		return false;
	}

	if (!ApplyRasterDisplayData(
		absolute_path,
		display_data)) {
		return false;
	}

	// 打开工程恢复时，task_state_ 中已经装有新任务的完整状态，
	// 不能把工程内的研究区和样本清除。
	if (!is_restoring_state_) {
		ClearStudyAreaAndDependentState(
			tr("分类图已更换，旧研究区、样本和报告已清理。"));
	}

	// 地图显示成功后才更新正式状态。
	task_state_.classification_map_path =
		absolute_path;

	task_state_.classification_crs_wkt =
		raster_info.crs_info.normalized_wkt;

	const QString display_path =
		QDir::toNativeSeparators(
			absolute_path);

	const QString
		display_coordinate_system =
		display_data
		.coordinate_system
		.trimmed()
		.isEmpty()
		? tr("未定义")
		: display_data
		.coordinate_system;

	classification_metadata_tree_widget_->clear();

	const QString file_name =
		QFileInfo(absolute_path).fileName();

	AddMetadataRow(
		classification_metadata_tree_widget_,
		tr("状态"),
		tr("已加载"),
		true,
		style()->standardIcon(
			QStyle::SP_DialogApplyButton));

	AddMetadataRow(
		classification_metadata_tree_widget_,
		tr("文件名"),
		file_name,
		true);

	AddMetadataRow(
		classification_metadata_tree_widget_,
		tr("坐标系"),
		display_coordinate_system,
		true);

	AddMetadataRow(
		classification_metadata_tree_widget_,
		tr("空间范围"),
		FormatExtent(display_data.extent),
		true);

	AddMetadataRow(
		classification_metadata_tree_widget_,
		tr("栅格尺寸（列 × 行）"),
		tr("%1 × %2")
		.arg(raster_info.width)
		.arg(raster_info.height),
		true);

	AddMetadataRow(
		classification_metadata_tree_widget_,
		tr("波段数"),
		QString::number(raster_info.band_count),
		false);

	AddMetadataRow(
		classification_metadata_tree_widget_,
		tr("数据类型"),
		raster_info.data_type_name,
		false);

	AddMetadataRow(
		classification_metadata_tree_widget_,
		tr("完整路径"),
		display_path,
		false);

	{
		QSignalBlocker blocker(
			layer_tree_widget_);

		if (classification_layer_item_ ==
			nullptr) {
			classification_layer_item_ =
				new QTreeWidgetItem();

			classification_layer_item_->
				setFlags(
					classification_layer_item_->
					flags() |
					Qt::ItemIsUserCheckable |
					Qt::ItemIsSelectable |
					Qt::ItemIsEnabled);

			classification_layer_item_->
				setCheckState(
					0,
					Qt::Checked);

			layer_tree_widget_->
				insertTopLevelItem(
					0,
					classification_layer_item_);
		}

		const QString file_name =
			QFileInfo(absolute_path)
			.fileName();

		classification_layer_item_->
			setText(
				0,
				tr("分类图：%1")
				.arg(file_name));

		classification_layer_item_->
			setText(
				1,
				tr("已加载"));

		classification_layer_item_->
			setIcon(
				1,
				style()->standardIcon(
					QStyle::SP_DialogApplyButton));

		classification_layer_item_->
			setToolTip(
				1,
				tr("分类图图层已成功加载"));

		classification_layer_item_->
			setToolTip(
				0,
				display_path);

		classification_layer_item_->
			setData(
				0,
				Qt::UserRole,
				QStringLiteral(
					"classification_map"));

		classification_layer_item_->
			setData(
				0,
				Qt::UserRole + 1,
				absolute_path);
	}

	layer_tree_widget_->setCurrentItem(
		classification_layer_item_);

	if (data_import_page_index_ >= 0) {
		task_tab_widget_->setCurrentIndex(
			data_import_page_index_);
	}

	// 最后提交底层 Reader。
	++sampling_generation_;
	raster_reader_ =
		std::move(candidate_reader);

	AppendLog(
		tr("[数据] 分类图加载和显示成功：%1")
		.arg(display_path));

	statusBar()->showMessage(
		tr("分类图加载成功"),
		5000);

	// 分类图变化后，按类别分层的旧统计已经失效。
	InvalidateStratumPlan();
	RefreshSamplingDesign();

	if (!is_restoring_state_) {
		has_active_task_ = true;
	}

	MarkDirty();
	return true;
}

void RemoteSamplingValidator::
HandleAddStudyArea() {
	if (is_sampling_busy_) return;
	QString initial_directory;
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("请等待批处理队列结束后再替换研究区。"));
		return;
	}
	if (!task_state_.study_area_path.isEmpty()) {
		initial_directory =
			QFileInfo(task_state_.study_area_path)
			.absolutePath();
	}

	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择研究区"),
			initial_directory,
			tr("研究区文件 (*.shp *.geojson *.json);;"
				"ESRI Shapefile (*.shp);;"
				"GeoJSON (*.geojson *.json);;"
				"所有文件 (*.*)"));

	// 用户取消时不改变现有状态。
	if (file_path.isEmpty()) {
		return;
	}

	AppendLog(
		tr("[研究区] 开始读取：%1")
		.arg(
			QDir::toNativeSeparators(
				file_path)));

	emit StudyAreaLoadRequested(
		file_path);
}

void RemoteSamplingValidator::
HandleStudyAreaLoadRequested(
	const QString& file_path) {
	LoadStudyArea(file_path);
}

bool RemoteSamplingValidator::
LoadStudyArea(
	const QString& file_path) {
	if (is_sampling_busy_) return false;
	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		ShowStudyAreaError(
			file_path,
			tr("请先成功加载分类图。"));
		return false;
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	const sampling::RasterExtent& raster_extent =
		raster_reader_->info().extent;

	const sampling::MapExtent target_extent = {
		raster_extent.min_x,
		raster_extent.min_y,
		raster_extent.max_x,
		raster_extent.max_y,
	};

	const sampling::CrsValidationResult crs_result =
		sampling::CrsService::ValidateDataset(
			absolute_path,
			raster_reader_->info()
			.crs_info.normalized_wkt,
			target_extent,
			true,
			QString(),
			sampling::CrsDatasetType::kVector);

	if (!crs_result.IsUsable()) {
		ShowStudyAreaError(
			absolute_path,
			crs_result.errors.join(
				QStringLiteral("\n")));
		return false;
	}

	if (crs_result.extent_checked &&
		!crs_result.intersects_target) {
		ShowStudyAreaError(
			absolute_path,
			tr("研究区转换到分类图 CRS 后，"
				"与分类栅格没有空间相交。"));
		return false;
	}
	if (!is_restoring_state_ &&
		!ConfirmCrsValidation(
			this,
			tr("确认研究区坐标系"),
			crs_result)) {
		return false;
	}

	auto candidate_reader =
		std::make_unique<
		sampling::VectorReader>();

	const sampling::OperationResult
		open_result =
		candidate_reader->OpenRoi(
			absolute_path,
			raster_reader_->
			info()
			.projection_wkt);

	if (!open_result.ok) {
		ShowStudyAreaError(
			absolute_path,
			open_result.message);
		return false;
	}

	const sampling::
		StudyAreaDisplayData&
		display_data =
		candidate_reader->
		display_data();

	const bool has_dependent_data =
		!task_state_.samples.isEmpty() ||
		!task_state_.review_records.isEmpty() ||
		task_state_.has_valid_accuracy_report ||
		!task_state_.accuracy_report.class_list.isEmpty() ||
		task_state_.accuracy_report.total_samples > 0 ||
		!task_state_.report_path.isEmpty();

	if (!is_restoring_state_ &&
		has_dependent_data &&
		!ConfirmDataReplacement(
			this,
			tr("替换研究区"),
			tr("成功替换研究区后，将清除 %1 个样本、"
				"%2 条确认历史和已有精度报告。\n\n"
				"该操作无法撤销。建议先保存当前任务。\n\n"
				"是否继续？")
			.arg(task_state_.samples.size())
			.arg(task_state_.review_records.size()))) {
		return false;
	}

	if (!ApplyStudyAreaDisplayData(
		absolute_path,
		display_data)) {
		return false;
	}

	if (!is_restoring_state_) {
		ClearSamplesAndReport(
			tr("研究区已更换，旧样本、确认记录和报告已清理。"));
	}

	const sampling::RoiInfo&
		roi_info =
		candidate_reader->info();

	++sampling_generation_;
	vector_reader_ =
		std::move(candidate_reader);

	task_state_.study_area_source_crs_wkt =
		crs_result.source.normalized_wkt;

	task_state_.study_area_coordinate_crs_wkt =
		crs_result.target.normalized_wkt;

	ApplyStudyAreaLoadResult(
		absolute_path,
		true,
		QString(),
		tr("Polygon / MultiPolygon"),
		roi_info.feature_count,
		display_data.coordinate_system,
		FormatExtent(
			display_data.extent));

	return true;
}

void RemoteSamplingValidator::
HandleImportSamplePoints() {
	if (is_sampling_busy_) return;
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("请等待批处理队列结束后再导入样本点。"));
		return;
	}
	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		QMessageBox::warning(
			this,
			tr("无法导入样本点"),
			tr("请先加载分类图，以确定样本点的目标坐标系。"));
		return;
	}

	QString initial_directory;

	if (!task_state_.sample_path.isEmpty()) {
		initial_directory =
			QFileInfo(task_state_.sample_path)
			.absolutePath();
	}

	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("导入样本点"),
			initial_directory,
			tr("样本文件 "
				"(*.csv *.shp *.geojson *.json *.gpkg);;"
				"CSV (*.csv);;"
				"ESRI Shapefile (*.shp);;"
				"GeoJSON (*.geojson *.json);;"
				"GeoPackage (*.gpkg);;"
				"所有文件 (*.*)"));

	// 取消时不能改变旧样本。
	if (file_path.isEmpty()) {
		return;
	}
	QString explicit_source_crs;

	if (QFileInfo(file_path).suffix().compare(
		QStringLiteral("csv"),
		Qt::CaseInsensitive) == 0) {
		bool accepted = false;

		explicit_source_crs =
			QInputDialog::getText(
				this,
				tr("指定 CSV 源坐标系"),
				tr("CSV 不包含 CRS。请输入源 EPSG 或 WKT，"
					"例如 EPSG:4326："),
				QLineEdit::Normal,
				QString(),
				&accepted)
			.trimmed();

		if (!accepted) {
			return;
		}

		if (explicit_source_crs.isEmpty()) {
			QMessageBox::warning(
				this,
				tr("缺少 CSV 源坐标系"),
				tr("禁止把 CSV 默认为分类图坐标系。"
					"必须明确输入源 EPSG 或 WKT。"));
			return;
		}
	}

	if (!MaybeResolveUnsavedReview()) {
		return;
	}

	LoadSamplePoints(
		file_path,
		explicit_source_crs);
}

void RemoteSamplingValidator::
HandleExportSamplePoints() {
	if (task_state_.samples.isEmpty()) {
		QMessageBox::warning(
			this,
			tr("无法导出样本"),
			tr("当前没有可导出的样本。"));
		return;
	}

	if (!MaybeResolveUnsavedReview()) {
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
			tr("导出样本 CSV"),
			initial_directory);

	if (file_path.isEmpty()) {
		statusBar()->showMessage(
			tr("已取消导出抽样点"),
			3000);
		return;
	}

	if (!file_path.endsWith(
		QStringLiteral(".csv"),
		Qt::CaseInsensitive)) {
		file_path += QStringLiteral(".csv");
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	const sampling::OperationResult result =
		sampling::SampleIo::ExportCsv(
			task_state_.samples,
			absolute_path);

	if (!result.ok) {
		const QString display_path =
			QDir::toNativeSeparators(
				absolute_path);

		QMessageBox::warning(
			this,
			tr("样本导出失败"),
			tr("无法导出样本 CSV：\n%1\n\n原因：%2")
			.arg(
				display_path,
				result.message));

		AppendLog(
			tr("[样本][错误] 导出 CSV 失败；"
				"路径=%1；原因=%2")
			.arg(
				display_path,
				result.message));

		statusBar()->showMessage(
			tr("样本导出失败"),
			5000);
		return;
	}

	task_state_.sample_path =
		absolute_path;

	// 新导出的 CSV 保存当前内存坐标；通常应记录分类图 CRS，
	// 但部分旧工程可以恢复样本而尚未重新打开分类图。
	// 导出成功不应因缺少运行时 RasterReader 而崩溃；仅在目标
	// CRS 确实可用时刷新元数据，否则保留工程中已有的 CRS 语义。
	if (raster_reader_ != nullptr && raster_reader_->IsOpen()) {
		const QString target_crs =
			raster_reader_->info().crs_info.normalized_wkt;
		task_state_.sample_source_crs_wkt = target_crs;
		task_state_.sample_coordinate_crs_wkt = target_crs;
	}

	UpdateSampleLayerNode();
	MarkDirty();

	AppendLog(
		tr("[样本] CSV 导出成功：%1；样本总数：%2")
		.arg(
			QDir::toNativeSeparators(
				absolute_path))
		.arg(task_state_.samples.size()));

	statusBar()->showMessage(
		tr("样本 CSV 导出成功，共 %1 个")
		.arg(task_state_.samples.size()),
		5000);
}

bool RemoteSamplingValidator::LoadSamplePoints(
	const QString& file_path,
	const QString& explicit_source_crs) {
	if (is_sampling_busy_) return false;
	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		ShowSamplePointsError(
			file_path,
			tr("请先成功加载分类图。"));
		return false;
	}

	if (map_canvas_ == nullptr ||
		layer_tree_widget_ == nullptr ||
		sample_metadata_tree_widget_ ==
		nullptr) {
		ShowSamplePointsError(
			file_path,
			tr("样本点界面尚未初始化。"));
		return false;
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	// 必须使用临时状态，失败时不能覆盖旧样本和旧 CRS。
	QVector<sampling::Sample> next_samples;
	sampling::OperationResult read_result;

	QString next_sample_source_crs_wkt;

	QString next_sample_coordinate_crs_wkt =
		raster_reader_->info()
		.crs_info.normalized_wkt;

	if (QFileInfo(absolute_path)
		.suffix()
		.compare(
			QStringLiteral("csv"),
			Qt::CaseInsensitive) == 0) {
		read_result =
			sampling::SampleIo::ImportCsv(
				absolute_path,
				&next_samples);
	}
	else {
		const QString target_projection_wkt =
			raster_reader_->info()
			.crs_info.normalized_wkt;

		if (target_projection_wkt
			.trimmed()
			.isEmpty()) {
			ShowSamplePointsError(
				file_path,
				tr("分类图没有有效坐标系，"
					"无法确定样本点的目标坐标系。"));
			return false;
		}

		const sampling::RasterExtent& raster_extent =
			raster_reader_->info().extent;

		const sampling::MapExtent target_extent = {
			raster_extent.min_x,
			raster_extent.min_y,
			raster_extent.max_x,
			raster_extent.max_y,
		};

		const sampling::CrsValidationResult
			crs_validation =
			sampling::CrsService::ValidateDataset(
				absolute_path,
				target_projection_wkt,
				target_extent,
				true,
				QString(),
				sampling::CrsDatasetType::kVector);

		if (!crs_validation.IsUsable()) {
			ShowSamplePointsError(
				absolute_path,
				crs_validation.errors.join(
					QStringLiteral("\n")));
			return false;
		}

		if (crs_validation.extent_checked &&
			!crs_validation.intersects_target) {
			ShowSamplePointsError(
				absolute_path,
				tr("样本图层转换到分类图 CRS 后，"
					"与分类栅格没有空间相交。"));
			return false;
		}
		if (!is_restoring_state_ &&
			!ConfirmCrsValidation(
				this,
				tr("确认样本点坐标系"),
				crs_validation)) {
			return false;
		}
		next_sample_source_crs_wkt =
			crs_validation.source.normalized_wkt;

		next_sample_coordinate_crs_wkt =
			crs_validation.target.normalized_wkt;

		sampling::VectorReader sample_reader;

		read_result =
			sample_reader.ReadSamples(
				absolute_path,
				&next_samples,
				target_projection_wkt);
	}

	if (!read_result.ok) {
		ShowSamplePointsError(
			absolute_path,
			read_result.message);
		return false;
	}

	QString sample_validation_error;

	const QString target_crs =
		raster_reader_->info()
		.crs_info.normalized_wkt;

	QString source_crs =
		explicit_source_crs.trimmed();

	if (QFileInfo(absolute_path).suffix().compare(
		QStringLiteral("csv"),
		Qt::CaseInsensitive) == 0) {
		if (source_crs.isEmpty()) {
			source_crs =
				task_state_.sample_source_crs_wkt;
		}

		if (source_crs.isEmpty()) {
			ShowSamplePointsError(
				absolute_path,
				tr("CSV 缺少明确的源 CRS，禁止按分类图 CRS 解释。"));
			return false;
		}

		const sampling::CrsValidationResult validation =
			sampling::CrsService::Compare(
				source_crs,
				target_crs);

		if (!validation.IsUsable()) {
			ShowSamplePointsError(
				absolute_path,
				validation.errors.join(
					QStringLiteral("\n")));
			return false;
		}

		if (!is_restoring_state_ &&
			!ConfirmCrsValidation(
				this,
				tr("确认 CSV 样本坐标系"),
				validation)) {
			return false;
		}

		QVector<QPointF> points;
		points.reserve(next_samples.size());

		for (const sampling::Sample& sample :
			next_samples) {
			points.append(
				QPointF(sample.x, sample.y));
		}

		const sampling::OperationResult
			transform_result =
			sampling::CrsService::TransformPoints(
				validation.source.normalized_wkt,
				validation.target.normalized_wkt,
				&points);

		if (!transform_result.ok) {
			ShowSamplePointsError(
				absolute_path,
				transform_result.message);
			return false;
		}

		for (int index = 0;
			index < next_samples.size();
			++index) {
			next_samples[index].x =
				points[index].x();

			next_samples[index].y =
				points[index].y();
		}

		next_sample_source_crs_wkt =
			validation.source.normalized_wkt;

		next_sample_coordinate_crs_wkt =
			validation.target.normalized_wkt;
	}

	if (!ValidateImportedSamples(
		next_samples,
		&sample_validation_error)) {
		ShowSamplePointsError(
			absolute_path,
			tr("样本数据校验失败：%1")
			.arg(sample_validation_error));
		return false;
	}

	const sampling::RasterExtent& raster_extent =
		raster_reader_->info().extent;

	int outside_raster_count = 0;
	int outside_study_area_count = 0;

	for (const sampling::Sample& sample :
		next_samples) {
		const bool inside_raster =
			sample.x >= raster_extent.min_x &&
			sample.x <= raster_extent.max_x &&
			sample.y >= raster_extent.min_y &&
			sample.y <= raster_extent.max_y;

		if (!inside_raster) {
			++outside_raster_count;
			continue;
		}

		if (vector_reader_ != nullptr &&
			vector_reader_->IsOpen() &&
			!vector_reader_->Contains(
				sample.x,
				sample.y)) {
			++outside_study_area_count;
		}
	}

	if (outside_raster_count > 0) {
		ShowSamplePointsError(
			absolute_path,
			tr("转换后有 %1 个样本位于分类栅格范围外，"
				"为避免坐标系或轴顺序错误，本次导入已取消。")
			.arg(outside_raster_count));
		return false;
	}

	if (outside_study_area_count > 0) {
		ShowSamplePointsError(
			absolute_path,
			tr("转换后有 %1 个样本位于当前研究区外，"
				"本次导入已取消。")
			.arg(outside_study_area_count));
		return false;
	}
	const bool has_previous_results =
		!task_state_.samples.isEmpty() ||
		!task_state_.review_records.isEmpty() ||
		task_state_.has_valid_accuracy_report ||
		!task_state_.accuracy_report.class_list.isEmpty() ||
		task_state_.accuracy_report.total_samples > 0 ||
		!task_state_.report_path.isEmpty();

	if (!is_restoring_state_ &&
		has_previous_results &&
		!ConfirmDataReplacement(
			this,
			tr("替换样本点"),
			tr("导入成功后，将替换当前 %1 个样本，"
				"并清除 %2 条确认历史和已有精度报告。\n\n"
				"已选择的新文件包含 %3 个有效样本。"
				"该操作无法撤销。\n\n"
				"是否继续？")
			.arg(task_state_.samples.size())
			.arg(task_state_.review_records.size())
			.arg(next_samples.size()))) {
		return false;
	}

	task_state_.sample_path =
		absolute_path;

	task_state_.sample_source_crs_wkt =
		next_sample_source_crs_wkt;

	task_state_.sample_coordinate_crs_wkt =
		next_sample_coordinate_crs_wkt;

	++sampling_generation_;
	task_state_.samples =
		std::move(next_samples);

	// 新导入的样本不能继续使用上一批样本的确认历史。
	task_state_.review_records.clear();

	ClearAccuracyReport(
		tr("样本已重新导入，"
			"请重新生成精度报告。"));

	selected_sample_index_ =
		task_state_.samples.isEmpty()
		? -1
		: 0;

	review_form_dirty_ = false;

	RefreshSampleViews();

	if (sample_points_layer_item_ != nullptr) {
		layer_tree_widget_->setCurrentItem(
			sample_points_layer_item_);
	}

	if (sample_confirmation_page_index_ >= 0) {
		task_tab_widget_->setCurrentIndex(
			sample_confirmation_page_index_);
	}

	AppendLog(
		tr("[样本] 导入成功：%1；样本总数：%2")
		.arg(
			QDir::toNativeSeparators(
				absolute_path))
		.arg(task_state_.samples.size()));

	statusBar()->showMessage(
		tr("样本点导入成功，共 %1 个")
		.arg(task_state_.samples.size()),
		5000);

	MarkDirty();
	return true;
}

void RemoteSamplingValidator::
HandleConvertVectorFile() {
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("请等待批处理结束后再转换矢量文件。"));
		return;
	}

	const QString source_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择需要转换的矢量文件"),
			QString(),
			tr("矢量文件 "
				"(*.shp *.geojson *.json *.gpkg);;"
				"ESRI Shapefile (*.shp);;"
				"GeoJSON (*.geojson *.json);;"
				"GeoPackage (*.gpkg);;"
				"所有文件 (*.*)"));

	if (source_path.isEmpty()) {
		return;
	}

	QString default_target_crs =
		QStringLiteral("EPSG:4326");

	if (raster_reader_ != nullptr &&
		raster_reader_->IsOpen() &&
		!raster_reader_->info()
		.crs_info.normalized_wkt.isEmpty()) {
		default_target_crs =
			raster_reader_->info()
			.crs_info.normalized_wkt;
	}

	bool accepted = false;

	const QString target_crs =
		QInputDialog::getText(
			this,
			tr("指定目标坐标系"),
			tr("请输入目标 EPSG 或 WKT，"
				"例如 EPSG:4326、EPSG:3857："),
			QLineEdit::Normal,
			default_target_crs,
			&accepted)
		.trimmed();

	if (!accepted) {
		return;
	}

	if (target_crs.isEmpty()) {
		QMessageBox::warning(
			this,
			tr("缺少目标坐标系"),
			tr("必须明确指定目标 EPSG 或 WKT。"));
		return;
	}

	QString selected_filter;

	QString output_path =
		QFileDialog::getSaveFileName(
			this,
			tr("保存转换后的矢量文件"),
			QDir(
				QFileInfo(source_path)
				.absolutePath())
			.filePath(
				QFileInfo(source_path)
				.completeBaseName() +
				QStringLiteral("_converted.gpkg")),
			tr("GeoPackage (*.gpkg);;"
				"ESRI Shapefile (*.shp);;"
				"GeoJSON (*.geojson *.json)"),
			&selected_filter);

	if (output_path.isEmpty()) {
		return;
	}

	if (QFileInfo(output_path).suffix().isEmpty()) {
		if (selected_filter.contains(
			QStringLiteral("Shapefile"))) {
			output_path += QStringLiteral(".shp");
		}
		else if (selected_filter.contains(
			QStringLiteral("GeoJSON"))) {
			output_path += QStringLiteral(".geojson");
		}
		else {
			output_path += QStringLiteral(".gpkg");
		}
	}

	AppendLog(
		tr("[坐标转换][矢量] 开始；源=%1；输出=%2")
		.arg(
			QDir::toNativeSeparators(
				source_path),
			QDir::toNativeSeparators(
				output_path)));

	statusBar()->showMessage(
		tr("正在转换矢量坐标系……"));

	sampling::BatchJobRequest request;
	request.operation = sampling::BatchOperation::kReproject;
	request.dataset_type = sampling::BatchDatasetType::kVector;
	request.input_path = QFileInfo(source_path).absoluteFilePath();
	request.output_path = QFileInfo(output_path).absoluteFilePath();
	request.source_crs = QString();
	request.target_crs = target_crs;
	request.repair_geometry = true;
	SubmitConversionJob(request);
}

void RemoteSamplingValidator::
HandleConvertRasterFile() {
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("请等待批处理结束后再转换栅格文件。"));
		return;
	}

	const QString source_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择需要转换的栅格文件"),
			QString(),
			tr("栅格数据 (*.tif *.tiff *.jp2 *.h5 *.hdf5 "
				"*.img *.dat *.ntf *.nitf *.bmp *.gif *.png "
				"*.jpg *.jpeg);;"
				"所有文件 (*.*)"));

	if (source_path.isEmpty()) {
		return;
	}

	QString default_target_crs =
		QStringLiteral("EPSG:4326");

	if (raster_reader_ != nullptr &&
		raster_reader_->IsOpen() &&
		!raster_reader_->info()
		.crs_info.normalized_wkt.isEmpty()) {
		default_target_crs =
			raster_reader_->info()
			.crs_info.normalized_wkt;
	}

	bool accepted = false;

	const QString target_crs =
		QInputDialog::getText(
			this,
			tr("指定目标坐标系"),
			tr("请输入目标 EPSG 或 WKT，"
				"例如 EPSG:4326、EPSG:3857："),
			QLineEdit::Normal,
			default_target_crs,
			&accepted)
		.trimmed();

	if (!accepted) {
		return;
	}

	if (target_crs.isEmpty()) {
		QMessageBox::warning(
			this,
			tr("缺少目标坐标系"),
			tr("必须明确指定目标 EPSG 或 WKT。"));
		return;
	}

	const QStringList content_choices = {
		tr("分类栅格"),
		tr("连续影像"),
	};

	const QString content_choice =
		QInputDialog::getItem(
			this,
			tr("选择栅格内容类型"),
			tr("分类栅格只能使用最近邻重采样："),
			content_choices,
			0,
			false,
			&accepted);

	if (!accepted) {
		return;
	}

	const sampling::RasterContentType content_type =
		content_choice == tr("分类栅格")
		? sampling::RasterContentType::kClassification
		: sampling::RasterContentType::kContinuous;

	sampling::RasterResampling resampling =
		sampling::RasterResampling::kNearest;

	if (content_type ==
		sampling::RasterContentType::kContinuous) {
		const QStringList resampling_choices = {
			tr("最近邻"),
			tr("双线性"),
			tr("三次卷积"),
		};

		const QString resampling_choice =
			QInputDialog::getItem(
				this,
				tr("选择重采样方法"),
				tr("请选择连续影像的重采样方法："),
				resampling_choices,
				1,
				false,
				&accepted);

		if (!accepted) {
			return;
		}

		if (resampling_choice == tr("双线性")) {
			resampling =
				sampling::RasterResampling::kBilinear;
		}
		else if (
			resampling_choice == tr("三次卷积")) {
			resampling =
				sampling::RasterResampling::kCubic;
		}
	}

	QString output_path =
		QFileDialog::getSaveFileName(
			this,
			tr("保存转换后的栅格文件"),
			QDir(
				QFileInfo(source_path)
				.absolutePath())
			.filePath(
				QFileInfo(source_path)
				.completeBaseName() +
				QStringLiteral("_converted.tif")),
			tr("GeoTIFF (*.tif *.tiff)"));

	if (output_path.isEmpty()) {
		return;
	}

	if (QFileInfo(output_path).suffix().isEmpty()) {
		output_path += QStringLiteral(".tif");
	}

	AppendLog(
		tr("[坐标转换][栅格] 开始；源=%1；输出=%2")
		.arg(
			QDir::toNativeSeparators(
				source_path),
			QDir::toNativeSeparators(
				output_path)));

	statusBar()->showMessage(
		tr("正在转换栅格坐标系……"));

	sampling::BatchJobRequest request;
	request.operation = sampling::BatchOperation::kReproject;
	request.dataset_type = sampling::BatchDatasetType::kRaster;
	request.input_path = QFileInfo(source_path).absoluteFilePath();
	request.output_path = QFileInfo(output_path).absoluteFilePath();
	request.source_crs = QString();
	request.target_crs = target_crs;
	request.raster_content = content_type;
	request.resampling = resampling;
	SubmitConversionJob(request);
}

void RemoteSamplingValidator::
UpdateSampleLayerNode() {
	if (sample_metadata_tree_widget_ == nullptr ||
		layer_tree_widget_ == nullptr) {
		return;
	}

	const int sample_count =
		task_state_.samples.size();

	const bool has_associated_file =
		!task_state_.sample_path.isEmpty();

	const QString display_path =
		has_associated_file
		? QDir::toNativeSeparators(
			task_state_.sample_path)
		: tr("任务内生成，尚未关联文件");

	sample_metadata_tree_widget_->clear();

	AddMetadataRow(
		sample_metadata_tree_widget_,
		tr("状态"),
		tr("已就绪"),
		true,
		style()->standardIcon(
			QStyle::SP_DialogApplyButton));

	AddMetadataRow(
		sample_metadata_tree_widget_,
		tr("来源"),
		has_associated_file
		? tr("关联文件")
		: tr("任务内生成"),
		true);

	if (has_associated_file) {
		AddMetadataRow(
			sample_metadata_tree_widget_,
			tr("文件名"),
			QFileInfo(
				task_state_.sample_path).fileName(),
			true);
	}

	AddMetadataRow(
		sample_metadata_tree_widget_,
		tr("样本总数"),
		QString::number(sample_count),
		true);

	if (has_associated_file) {
		AddMetadataRow(
			sample_metadata_tree_widget_,
			tr("完整路径"),
			display_path,
			false);
	}

	{
		QSignalBlocker blocker(
			layer_tree_widget_);

		if (sample_points_layer_item_ ==
			nullptr) {
			sample_points_layer_item_ =
				new QTreeWidgetItem();

			sample_points_layer_item_->setFlags(
				sample_points_layer_item_->flags() |
				Qt::ItemIsUserCheckable |
				Qt::ItemIsSelectable |
				Qt::ItemIsEnabled);

			layer_tree_widget_->addTopLevelItem(
				sample_points_layer_item_);
		}

		const QString file_name =
			task_state_.sample_path.isEmpty()
			? tr("样本列表")
			: QFileInfo(
				task_state_.sample_path)
			.fileName();

		sample_points_layer_item_->setText(
			0,
			tr("样本点：%1（%2）")
			.arg(file_name)
			.arg(sample_count));

		sample_points_layer_item_->setText(
			1,
			tr("已加载"));

		sample_points_layer_item_->setIcon(
			1,
			style()->standardIcon(
				QStyle::SP_DialogApplyButton));

		sample_points_layer_item_->setToolTip(
			1,
			tr("样本点图层已成功加载"));

		sample_points_layer_item_->setToolTip(
			0,
			tr("路径：%1\n样本总数：%2")
			.arg(display_path)
			.arg(sample_count));

		sample_points_layer_item_->setData(
			0,
			Qt::UserRole,
			QStringLiteral("sample_points"));

		sample_points_layer_item_->setData(
			0,
			Qt::UserRole + 1,
			task_state_.sample_path);

		sample_points_layer_item_->setData(
			0,
			Qt::UserRole + 2,
			sample_count);

		sample_points_layer_item_->setCheckState(
			0,
			task_state_.sample_layer_visible
			? Qt::Checked
			: Qt::Unchecked);
	}
}

void RemoteSamplingValidator::HandleLayerItemChanged(
	QTreeWidgetItem* item,
	int column) {
	if (item == nullptr ||
		column != 0 ||
		map_canvas_ == nullptr) {
		return;
	}

	const QString layer_type =
		item->data(
			0,
			Qt::UserRole).toString();

	const bool visible =
		item->checkState(0) == Qt::Checked;

	if (layer_type ==
		QStringLiteral("classification_map")) {
		map_canvas_->SetLayerVisible(
			MapLayerType::kClassificationMap,
			visible);

		task_state_.classification_layer_visible =
			visible;

		MarkDirty();

		AppendLog(
			visible
			? tr("[图层] 分类图已显示。")
			: tr("[图层] 分类图已隐藏。"));
		return;
	}

	if (layer_type ==
		QStringLiteral("study_area")) {
		map_canvas_->SetLayerVisible(
			MapLayerType::kStudyArea,
			visible);

		task_state_.study_area_layer_visible =
			visible;

		MarkDirty();

		AppendLog(
			visible
			? tr("[图层] 研究区已显示。")
			: tr("[图层] 研究区已隐藏。"));
		return;
	}

	if (layer_type ==
		QStringLiteral("sample_points")) {
		map_canvas_->SetLayerVisible(
			MapLayerType::kSamplePoints,
			visible);

		task_state_.sample_layer_visible =
			visible;

		MarkDirty();

		AppendLog(
			visible
			? tr("[图层] 样本点已显示。")
			: tr("[图层] 样本点已隐藏。"));
		return;
	}

	if (layer_type ==
		QStringLiteral("overlay_classification")) {
		const QString layer_id =
			item->data(
				0,
				Qt::UserRole + 1).toString();

		map_canvas_->SetRasterLayerVisible(
			layer_id,
			visible);

		for (OverlayClassificationLayer& layer :
			overlay_classification_layers_) {
			if (layer.layer_id == layer_id) {
				layer.visible = visible;
				break;
			}
		}

		AppendLog(
			visible
			? tr("[图层] 分类图叠加图层已显示。")
			: tr("[图层] 分类图叠加图层已隐藏。"));
		return;
	}

}

void RemoteSamplingValidator::MountOverlayClassificationLayer(
	const QString& file_path,
	const sampling::RasterDisplayData& data) {
	if (layer_tree_widget_ == nullptr ||
		map_canvas_ == nullptr) {
		return;
	}

	const QString layer_id =
		QDir::cleanPath(
			QFileInfo(file_path).absoluteFilePath());

	for (OverlayClassificationLayer& layer :
		overlay_classification_layers_) {
		if (layer.layer_id == layer_id) {
			layer.display_data = data;
			map_canvas_->SetRasterLayer(layer_id, data);
			return;
		}
	}

	QString error_message;
	if (!map_canvas_->SetRasterLayer(
		layer_id,
		data,
		&error_message)) {
		AppendLog(
			tr("[图层][错误] 无法挂载分类图：%1")
			.arg(error_message));
		return;
	}

	OverlayClassificationLayer layer;
	layer.layer_id = layer_id;
	layer.name = QFileInfo(file_path).fileName();
	layer.display_data = data;

	{
		QSignalBlocker blocker(layer_tree_widget_);
		layer.tree_item = new QTreeWidgetItem();
		layer.tree_item->setFlags(
			layer.tree_item->flags() |
			Qt::ItemIsUserCheckable |
			Qt::ItemIsSelectable |
			Qt::ItemIsEnabled);
		layer.tree_item->setCheckState(0, Qt::Checked);
		layer.tree_item->setText(
			0,
			tr("分类图：%1").arg(layer.name));
		layer.tree_item->setText(1, tr("叠加显示"));
		layer.tree_item->setData(
			0,
			Qt::UserRole,
			QStringLiteral("overlay_classification"));
		layer.tree_item->setData(
			0,
			Qt::UserRole + 1,
			layer_id);

		layer_tree_widget_->addTopLevelItem(
			layer.tree_item);
	}

	overlay_classification_layers_.push_back(
		std::move(layer));

	AppendLog(
		tr("[图层] 已挂载分类图：%1")
		.arg(QFileInfo(file_path).fileName()));
}

void RemoteSamplingValidator::HandleCurrentLayerChanged(
	QTreeWidgetItem* current,
	QTreeWidgetItem* previous) {
	if (previous != nullptr) {
		previous->setIcon(0, QIcon());
	}

	if (current == nullptr ||
		map_canvas_ == nullptr) {
		return;
	}

	current->setIcon(
		0,
		style()->standardIcon(
			QStyle::SP_ArrowRight));

	const QString layer_type =
		current->data(
			0,
			Qt::UserRole).toString();

	if (layer_type ==
		QStringLiteral("classification_map")) {
		map_canvas_->SetActiveLayer(
			MapLayerType::kClassificationMap);

		statusBar()->showMessage(
			tr("当前操作图层：分类图"),
			3000);
		return;
	}

	if (layer_type ==
		QStringLiteral("study_area")) {
		map_canvas_->SetActiveLayer(
			MapLayerType::kStudyArea);

		statusBar()->showMessage(
			tr("当前操作图层：研究区"),
			3000);
		return;
	}

	if (layer_type ==
		QStringLiteral("sample_points")) {
		map_canvas_->SetActiveLayer(
			MapLayerType::kSamplePoints);

		statusBar()->showMessage(
			tr("当前操作图层：样本点"),
			3000);
	}
}
