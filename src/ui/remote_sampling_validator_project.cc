#include "src/ui/remote_sampling_validator.h"
#include "src/ui/remote_sampling_validator_internal.h"
#include "src/ui/map_canvas.h"

#include "src/core/project_file.h"
#include "src/core/raster_reader.h"
#include "src/core/vector_reader.h"

#include <QtCore/QFileInfo>
#include <QtCore/QJsonObject>
#include <QtCore/QSignalBlocker>
#include <QtCore/QDir>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QTreeWidgetItem>
#include <QtWidgets/QAction>
#include <QtWidgets/QLabel>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QStatusBar>

using remote_sampling_validator_internal::SetTaskParseError;
using remote_sampling_validator_internal::TaskStateFromJson;
using remote_sampling_validator_internal::TaskStateToJson;

void RemoteSamplingValidator::MarkDirty() {
    if (is_restoring_state_) {
        return;
    }

    SetDirty(true);
}

void RemoteSamplingValidator::SetDirty(
    bool dirty) {
    is_dirty_ = dirty;
    UpdateWindowTitle();
}

void RemoteSamplingValidator::
UpdateWindowTitle() {
    const QString task_name =
        task_state_.task_name
        .trimmed()
        .isEmpty()
        ? tr("未命名任务")
        : task_state_.task_name;

    const QString dirty_mark =
        is_dirty_
        ? QStringLiteral("*")
        : QString();

    setWindowTitle(
        tr("%1%2 - 自动化遥感抽样验证软件")
        .arg(
            task_name,
            dirty_mark));
}

bool RemoteSamplingValidator::
MaybeContinueWithUnsavedChanges() {
    if (!is_dirty_) {
        return true;
    }

    const QMessageBox::StandardButton choice =
        QMessageBox::warning(
            this,
            tr("任务尚未保存"),
            tr("当前任务包含尚未保存的修改。\n"
                "是否先保存这些修改？"),
            QMessageBox::Save |
            QMessageBox::Discard |
            QMessageBox::Cancel,
            QMessageBox::Save);

    if (choice == QMessageBox::Save) {
        return SaveTask();
    }

    if (choice == QMessageBox::Discard) {
        return true;
    }

    return false;
}

bool RemoteSamplingValidator::
SaveTaskToFile(
    const QString& file_path) {
    if (file_path.trimmed().isEmpty()) {
        return false;
    }

    QString normalized_path =
        QFileInfo(file_path)
        .absoluteFilePath();

    if (!normalized_path.endsWith(
        QStringLiteral(".json"),
        Qt::CaseInsensitive)) {
        normalized_path +=
            QStringLiteral(".json");
    }

    const sampling::OperationResult save_result =
        sampling::ProjectFile::SaveJsonObject(
            TaskStateToJson(task_state_),
            normalized_path);

    if (!save_result.ok) {
        QMessageBox::critical(
            this,
            tr("保存工程失败"),
            tr("无法保存工程文件：\n%1\n\n原因：%2")
            .arg(
                QDir::toNativeSeparators(
                    normalized_path),
                save_result.message));
        return false;
    }

    current_project_path_ =
        normalized_path;

    SetDirty(false);

    AppendLog(
        tr("[任务] 工程保存成功：%1")
        .arg(
            QDir::toNativeSeparators(
                normalized_path)));

    statusBar()->showMessage(
        tr("工程保存成功"),
        5000);

    return true;
}

bool RemoteSamplingValidator::SaveTask() {
    QString target_path =
        current_project_path_;

    if (target_path.isEmpty()) {
        target_path =
            QFileDialog::getSaveFileName(
                this,
                tr("保存验证任务"),
                task_state_.task_name +
                QStringLiteral(".json"),
                tr("验证任务工程 (*.json)"));

        // 用户取消：不改变路径、状态和脏标记。
        if (target_path.isEmpty()) {
            return false;
        }
    }

    return SaveTaskToFile(
        target_path);
}

void RemoteSamplingValidator::
HandleSaveTask() {
    if (!MaybeResolveUnsavedReview()) {
        return;
    }

    SaveTask();
}

void RemoteSamplingValidator::
HandleNewTask() {
    if (is_batch_running_) {
        QMessageBox::information(
            this,
            tr("批处理正在运行"),
            tr("请等待批处理队列结束后再新建任务。"));

        return;
    }

    bool accepted = false;

    const QString task_name =
        QInputDialog::getText(
            this,
            tr("新建验证任务"),
            tr("任务名称："),
            QLineEdit::Normal,
            tr("未命名任务"),
            &accepted)
        .trimmed();

    // 用户取消或没有提供有效名称时不改变当前任务。
    if (!accepted) {
        return;
    }

    if (task_name.isEmpty()) {
        QMessageBox::warning(
            this,
            tr("无法新建任务"),
            tr("任务名称不能为空。"));
        return;
    }
    if (!MaybeResolveUnsavedReview()) {
        return;
    }
    if (!MaybeContinueWithUnsavedChanges()) {
        return;
    }

    ResetTaskUi();

    ValidationTaskState next_state;
    next_state.task_name =
        task_name;

    task_state_ =
        std::move(next_state);

    // ResetTaskUi() 执行时 task_state_ 还是旧任务，
    // 新状态提交后必须再刷新一次按钮和报告页。
    RefreshAccuracyEvaluationPage();

    current_project_path_.clear();

    SetDirty(true);

    AppendLog(
        tr("[任务] 已新建验证任务：%1")
        .arg(task_state_.task_name));

    statusBar()->showMessage(
        tr("已新建任务：%1")
        .arg(task_state_.task_name),
        5000);
}

void RemoteSamplingValidator::
HandleOpenTask() {
    if (is_batch_running_) {
        QMessageBox::information(
            this,
            tr("批处理正在运行"),
            tr("请等待批处理队列结束后再打开其他任务。"));

        return;
    }

    QString initial_directory;

    if (!current_project_path_.isEmpty()) {
        initial_directory =
            QFileInfo(current_project_path_)
            .absolutePath();
    }

    const QString file_path =
        QFileDialog::getOpenFileName(
            this,
            tr("打开验证任务"),
            initial_directory,
            tr("验证任务工程 (*.json);;"
                "所有文件 (*.*)"));

    // 取消文件对话框时不改变当前任务。
    if (file_path.isEmpty()) {
        return;
    }

    const QString absolute_path =
        QFileInfo(file_path)
        .absoluteFilePath();

    ValidationTaskState next_state;
    QString error_message;

    // 先读入临时状态。
    if (!ReadTaskFile(
        absolute_path,
        &next_state,
        &error_message)) {
        QMessageBox::critical(
            this,
            tr("打开工程失败"),
            error_message);
        return;
    }

    // 在替换当前任务前验证所有引用文件。
    if (!ValidateTaskReferences(
        next_state,
        &error_message)) {
        QMessageBox::critical(
            this,
            tr("打开工程失败"),
            error_message);
        return;
    }
    // 文件和引用都有效后，再处理当前任务未保存修改。
    if (!MaybeResolveUnsavedReview()) {
        return;
    }
    if (!MaybeContinueWithUnsavedChanges()) {
        return;
    }

    const ValidationTaskState previous_state =
        task_state_;

    const QString previous_project_path =
        current_project_path_;

    const bool previous_dirty =
        is_dirty_;

    if (!RestoreTaskState(
        next_state,
        &error_message)) {
        const QString open_error =
            error_message;

        QString rollback_error;

        const bool rollback_ok =
            RestoreTaskState(
                previous_state,
                &rollback_error);

        current_project_path_ =
            previous_project_path;

        SetDirty(previous_dirty);

        QString message =
            tr("新工程恢复失败，未切换任务。\n\n"
                "新工程失败原因：%1")
            .arg(open_error);

        if (!rollback_ok) {
            message +=
                tr("\n\n严重错误：旧任务界面回滚失败：%1")
                .arg(rollback_error);
        }
        else {
            message +=
                tr("\n\n旧任务已经恢复。");
        }

        QMessageBox::critical(
            this,
            tr("打开工程失败"),
            message);

        AppendLog(
            tr("[任务][错误] 打开工程失败；"
                "原因：%1；旧任务回滚：%2")
            .arg(open_error)
            .arg(
                rollback_ok
                ? tr("成功")
                : rollback_error));

        return;
    }

    current_project_path_ =
        absolute_path;

    SetDirty(false);

    AppendLog(
        tr("[任务] 工程打开成功：%1")
        .arg(
            QDir::toNativeSeparators(
                absolute_path)));

    statusBar()->showMessage(
        tr("工程打开成功"),
        5000);
}

bool RemoteSamplingValidator::
ReadTaskFile(
    const QString& file_path,
    ValidationTaskState* state,
    QString* error_message) const {
    if (state == nullptr) {
        SetTaskParseError(
            error_message,
            tr("工程状态输出为空。"));
        return false;
    }

    QJsonObject root;
    const sampling::OperationResult load_result =
        sampling::ProjectFile::LoadJsonObject(
            file_path,
            &root);

    if (!load_result.ok) {
        SetTaskParseError(
            error_message,
            load_result.message);
        return false;
    }

    return TaskStateFromJson(
        root,
        state,
        error_message);
}

bool RemoteSamplingValidator::
ValidateTaskReferences(
    const ValidationTaskState& state,
    QString* error_message) const {
    if (task_tab_widget_ == nullptr ||
        state.current_page_index < 0 ||
        state.current_page_index >=
        task_tab_widget_->count()) {
        SetTaskParseError(
            error_message,
            tr("工程中的当前页面编号超出范围。"));
        return false;
    }

    if (!state.study_area_path.isEmpty() &&
        state.classification_map_path
        .isEmpty()) {
        SetTaskParseError(
            error_message,
            tr("工程包含研究区，但没有分类图。"));
        return false;
    }

    if ((!state.sample_path.isEmpty() ||
        !state.samples.isEmpty()) &&
        state.classification_map_path
        .isEmpty()) {
        SetTaskParseError(
            error_message,
            tr("工程包含样本点，但没有分类图，"
                "无法确定样本点的目标坐标系。"));
        return false;
    }

    QStringList missing_files;

    const auto check_file =
        [&missing_files](
            const QString& label,
            const QString& path) {
                if (path.isEmpty()) {
                    return;
                }

                if (!QFileInfo::exists(path)) {
                    missing_files.append(
                        QStringLiteral("%1：%2")
                        .arg(
                            label,
                            QDir::
                            toNativeSeparators(
                                path)));
                }
        };

    check_file(
        tr("分类图"),
        state.classification_map_path);
    check_file(
        tr("研究区"),
        state.study_area_path);
    if (state.samples.isEmpty()) {
        check_file(
            tr("样本"),
            state.sample_path);
    }
    // 报告内容已嵌入工程文件；report_path 只是上次导出位置，
    // 即使 CSV 被移动或删除，也不应阻止工程恢复。
    check_file(
        tr("外部分层图层"),
        state.sampling_design
        .stratification_layer_path);

    check_file(
        tr("群单元图层"),
        state.sampling_design
        .cluster_layer_path);

    if (!missing_files.isEmpty()) {
        SetTaskParseError(
            error_message,
            tr("工程引用的下列文件不存在：\n\n%1")
            .arg(
                missing_files.join(
                    QStringLiteral("\n"))));
        return false;
    }

    // 在替换旧任务前验证 B 能否打开分类图。
    std::unique_ptr<sampling::RasterReader>
        test_raster_reader;

    if (!state
        .classification_map_path
        .isEmpty()) {
        test_raster_reader =
            std::make_unique<
            sampling::RasterReader>();

        const sampling::OperationResult
            raster_result =
            test_raster_reader->Open(
                state
                .classification_map_path);

        if (!raster_result.ok) {
            SetTaskParseError(
                error_message,
                tr("分类图恢复验证失败：%1")
                .arg(
                    raster_result
                    .message));
            return false;
        }
    }
    //临时test_samples
    if (!state.study_area_path.isEmpty()) {
        auto test_vector_reader =
            std::make_unique<
            sampling::VectorReader>();

        const sampling::OperationResult
            vector_result =
            test_vector_reader->OpenRoi(
                state.study_area_path,
                test_raster_reader->
                info()
                .projection_wkt);

        if (!vector_result.ok) {
            SetTaskParseError(
                error_message,
                tr("研究区恢复验证失败：%1")
                .arg(
                    vector_result
                    .message));
            return false;
        }
    }

    if (state.samples.isEmpty() &&
        !state.sample_path.isEmpty()) {
        sampling::VectorReader
            test_sample_reader;

        QVector<sampling::Sample>
            test_samples;

        const sampling::OperationResult
            sample_result =
            test_sample_reader.ReadSamples(
                state.sample_path,
                &test_samples,
                test_raster_reader->
                info()
                .projection_wkt);

        if (!sample_result.ok) {
            SetTaskParseError(
                error_message,
                tr("样本点恢复验证失败：%1")
                .arg(sample_result.message));
            return false;
        }
    }

    return true;
}

bool RemoteSamplingValidator::
RestoreTaskState(
    const ValidationTaskState& state,
    QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }

    is_restoring_state_ = true;

    ResetTaskUi();

    task_state_ = state;

    RestoreSamplingDesignControls(
        task_state_.sampling_design);

    if (!task_state_
        .classification_map_path
        .isEmpty() &&
        !LoadClassificationMap(
            task_state_
            .classification_map_path)) {
        is_restoring_state_ = false;

        SetTaskParseError(
            error_message,
            tr("分类图恢复失败。"));
        return false;
    }

    if (!task_state_.study_area_path
        .isEmpty() &&
        !LoadStudyArea(
            task_state_.study_area_path)) {
        is_restoring_state_ = false;

        SetTaskParseError(
            error_message,
            tr("研究区恢复失败。"));
        return false;
    }

    // 第 2 版工程的 samples 是确认结果的权威状态。
    // 第 1 版工程没有嵌入 samples，才读取外部样本文件。
    if (!task_state_.samples.isEmpty()) {
        selected_sample_index_ = 0;
        review_form_dirty_ = false;
        RefreshSampleViews();
    }
    else if (!task_state_.sample_path.isEmpty() &&
        !LoadSamplePoints(
            task_state_.sample_path)) {
        is_restoring_state_ = false;

        SetTaskParseError(
            error_message,
            tr("样本点恢复失败。"));

        return false;
    }

    RestoreLayerVisibility();
    RefreshAccuracyEvaluationPage();

    if (task_tab_widget_ != nullptr) {
        task_tab_widget_->setCurrentIndex(
            task_state_.current_page_index);
    }

    is_restoring_state_ = false;
    return true;
}

void RemoteSamplingValidator::
ResetTaskUi() {
    raster_reader_.reset();
    vector_reader_.reset();

    if (map_canvas_ != nullptr) {
        map_canvas_->ClearAllLayers();
    }

    if (layer_tree_widget_ != nullptr) {
        QSignalBlocker blocker(
            layer_tree_widget_);

        layer_tree_widget_->clear();
    }

    // clear() 已经删除节点，必须立即清空悬空指针。
    classification_layer_item_ = nullptr;
    study_area_layer_item_ = nullptr;
    sample_points_layer_item_ = nullptr;

    const auto reset_metadata_tree =
        [this](
            QTreeWidget* tree,
            const QString& message) {
                if (tree == nullptr) {
                    return;
                }

                tree->clear();

                auto* item =
                    new QTreeWidgetItem(tree);

                item->setText(
                    0,
                    tr("状态"));

                item->setText(
                    1,
                    message);
        };

    reset_metadata_tree(
        classification_metadata_tree_widget_,
        tr("尚未加载分类图"));

    reset_metadata_tree(
        study_area_metadata_tree_widget_,
        tr("尚未加载研究区"));

    reset_metadata_tree(
        sample_metadata_tree_widget_,
        tr("尚未导入样本点"));

    if (fit_classification_action_ !=
        nullptr) {
        fit_classification_action_->
            setEnabled(false);
    }

    if (fit_study_area_action_ !=
        nullptr) {
        fit_study_area_action_->
            setEnabled(false);
    }

    if (export_sample_points_action_ !=
        nullptr) {
        export_sample_points_action_->
            setEnabled(false);
    }

    if (task_tab_widget_ != nullptr) {
        QSignalBlocker blocker(
            task_tab_widget_);

        task_tab_widget_->
            setCurrentIndex(0);
    }
    selected_sample_index_ = -1;
    review_form_dirty_ = false;

    if (sample_table_widget_ != nullptr) {
        QSignalBlocker blocker(
            sample_table_widget_);

        sample_table_widget_->clearContents();
        sample_table_widget_->setRowCount(0);
        sample_table_widget_->clearSelection();
    }
    if (review_history_table_widget_ !=
        nullptr) {
        QSignalBlocker blocker(
            review_history_table_widget_);

        review_history_table_widget_->
            clearContents();

        review_history_table_widget_->
            setRowCount(0);
    }
    if (batch_task_table_widget_ != nullptr) {
        QSignalBlocker blocker(
            batch_task_table_widget_);

        batch_task_table_widget_->clearContents();
        batch_task_table_widget_->setRowCount(0);
        batch_task_table_widget_->clearSelection();
    }

    is_batch_running_ = false;
    next_batch_task_id_ = 1;
    UpdateBatchButtons();

    if (sample_statistics_label_ != nullptr) {
        sample_statistics_label_->setText(
            tr("样本总数：0　已确认：0　精度有效：0　待确认：0"));
    }

    ClearAccuracyReport(
        tr("暂无有效精度报告。"
            "请先完成样本确认并生成报告。"));

    ClearSelectedSample();
    RestoreSamplingDesignControls(
        SamplingDesignState());

}

void RemoteSamplingValidator::
ClearSamplesAndReport(
    const QString& reason) {
    task_state_.sample_path.clear();
    task_state_.samples.clear();
    task_state_.review_records.clear();
    task_state_.sample_layer_visible = true;

    selected_sample_index_ = -1;
    review_form_dirty_ = false;

    if (map_canvas_ != nullptr) {
        map_canvas_->ClearLayer(
            MapLayerType::kSamplePoints);
    }

    if (layer_tree_widget_ != nullptr &&
        sample_points_layer_item_ != nullptr) {
        QSignalBlocker blocker(
            layer_tree_widget_);

        const int item_index =
            layer_tree_widget_->
            indexOfTopLevelItem(
                sample_points_layer_item_);

        if (item_index >= 0) {
            delete layer_tree_widget_->
                takeTopLevelItem(item_index);
        }

        sample_points_layer_item_ = nullptr;
    }

    if (sample_metadata_tree_widget_ != nullptr) {
        sample_metadata_tree_widget_->clear();

        auto* status_item =
            new QTreeWidgetItem(
                sample_metadata_tree_widget_);

        status_item->setText(
            0,
            tr("状态"));

        status_item->setText(
            1,
            tr("尚未导入或生成样本点"));
    }

    if (export_sample_points_action_ != nullptr) {
        export_sample_points_action_->
            setEnabled(false);
    }

    RefreshSampleTable();
    RefreshSampleStatistics();
    RefreshReviewHistoryTable();
    ClearSelectedSample();
    ClearAccuracyReport(reason);
}

void RemoteSamplingValidator::
ClearStudyAreaAndDependentState(
    const QString& reason) {
    vector_reader_.reset();

    task_state_.study_area_path.clear();
    task_state_.study_area_layer_visible = true;

    if (map_canvas_ != nullptr) {
        map_canvas_->ClearLayer(
            MapLayerType::kStudyArea);
    }

    if (layer_tree_widget_ != nullptr &&
        study_area_layer_item_ != nullptr) {
        QSignalBlocker blocker(
            layer_tree_widget_);

        const int item_index =
            layer_tree_widget_->
            indexOfTopLevelItem(
                study_area_layer_item_);

        if (item_index >= 0) {
            delete layer_tree_widget_->
                takeTopLevelItem(item_index);
        }

        study_area_layer_item_ = nullptr;
    }

    if (study_area_metadata_tree_widget_ != nullptr) {
        study_area_metadata_tree_widget_->clear();

        auto* status_item =
            new QTreeWidgetItem(
                study_area_metadata_tree_widget_);

        status_item->setText(
            0,
            tr("状态"));

        status_item->setText(
            1,
            tr("尚未加载研究区"));
    }

    if (fit_study_area_action_ != nullptr) {
        fit_study_area_action_->setEnabled(false);
    }

    ClearSamplesAndReport(reason);
    InvalidateStratumPlan();
    InvalidateClusterInfo();
    RefreshSamplingDesign();
}

void RemoteSamplingValidator::
RestoreLayerVisibility() {
    if (layer_tree_widget_ == nullptr ||
        map_canvas_ == nullptr) {
        return;
    }

    QSignalBlocker blocker(
        layer_tree_widget_);

    if (classification_layer_item_ !=
        nullptr) {
        classification_layer_item_->
            setCheckState(
                0,
                task_state_
                .classification_layer_visible
                ? Qt::Checked
                : Qt::Unchecked);

        map_canvas_->SetLayerVisible(
            MapLayerType::kClassificationMap,
            task_state_
            .classification_layer_visible);
    }

    if (study_area_layer_item_ !=
        nullptr) {
        study_area_layer_item_->
            setCheckState(
                0,
                task_state_
                .study_area_layer_visible
                ? Qt::Checked
                : Qt::Unchecked);

        map_canvas_->SetLayerVisible(
            MapLayerType::kStudyArea,
            task_state_
            .study_area_layer_visible);
    }

    if (sample_points_layer_item_ !=
        nullptr) {
        sample_points_layer_item_->
            setCheckState(
                0,
                task_state_
                .sample_layer_visible
                ? Qt::Checked
                : Qt::Unchecked);

        map_canvas_->SetLayerVisible(
            MapLayerType::kSamplePoints,
            task_state_
            .sample_layer_visible);
    }
}