#include "src/ui/remote_sampling_validator.h"
#include "src/ui/remote_sampling_validator_internal.h"
#include "src/ui/map_canvas.h"
#include "src/ui/ui_theme.h"
#include "src/core/project_file.h"
#include "src/core/raster_reader.h"
#include "src/core/sample_io.h"
#include "src/core/vector_reader.h"
#include "src/core/crs_service.h"

#include <QtCore/QFileInfo>
#include <QtCore/QJsonObject>
#include <QtCore/QSignalBlocker>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QDir>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QTreeWidgetItem>
#include <QtWidgets/QAction>
#include <QtWidgets/QLabel>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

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
    RefreshTaskHomePage();
}

void RemoteSamplingValidator::
UpdateWindowTitle() {
	const QString dirty_mark =
		is_dirty_
		? QStringLiteral("*")
		: QString();

	setWindowTitle(
		tr("RSV 土地覆盖精度评估%1")
		.arg(
			dirty_mark));
}

bool RemoteSamplingValidator::
MaybeContinueWithUnsavedChanges() {
    if (!is_dirty_) {
        return true;
    }

    QMessageBox prompt(QMessageBox::Warning, tr("任务尚未保存"),
        tr("当前任务包含尚未保存的修改。\n是否先保存这些修改？"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    prompt.button(QMessageBox::Save)->setText(tr("保存任务"));
    prompt.button(QMessageBox::Discard)->setText(tr("不保存"));
    prompt.button(QMessageBox::Cancel)->setText(tr("取消"));
    prompt.setDefaultButton(QMessageBox::Save);
    const auto choice = prompt.exec();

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

    CaptureBatchDefaults();
    CaptureSeed47State();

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
        AppendLog(
            tr("[任务][错误] 工程保存失败；路径=%1；原因=%2")
            .arg(
                QDir::toNativeSeparators(
                    normalized_path),
                save_result.message));

        statusBar()->showMessage(
            tr("工程保存失败，修改仍未保存"),
            5000);
        return false;
    }

    current_project_path_ =
        normalized_path;
    has_active_task_ = true;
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
    if (is_sampling_busy_ || Seed47Busy()) return;
    if (is_batch_running_) {
        QMessageBox::information(
            this,
            tr("批处理正在运行"),
            tr("请等待批处理队列结束后再新建任务。"));

        return;
    }

    QDialog task_name_dialog(this);
    task_name_dialog.setWindowTitle(
        tr("新建验证任务"));

    auto* dialog_layout =
        new QVBoxLayout(&task_name_dialog);

    auto* task_name_label =
        new QLabel(
            tr("任务名称："),
            &task_name_dialog);

    auto* task_name_line_edit =
        new QLineEdit(&task_name_dialog);

    task_name_line_edit->setText(
        tr("未命名任务"));
    task_name_line_edit->selectAll();

    task_name_label->setBuddy(
        task_name_line_edit);

    auto* task_name_error_label =
        new QLabel(&task_name_dialog);

    task_name_error_label->setWordWrap(true);
    task_name_error_label->setVisible(false);

    UiTheme::SetTextRole(
        task_name_error_label,
        UiTheme::TextRole::kCaption);

    auto* dialog_button_box =
        new QDialogButtonBox(
            QDialogButtonBox::Ok |
            QDialogButtonBox::Cancel,
            &task_name_dialog);

    dialog_button_box->button(QDialogButtonBox::Cancel)->setText(tr("取消"));
    QPushButton* const create_task_button =
        dialog_button_box->button(
            QDialogButtonBox::Ok);

    create_task_button->setText(
        tr("创建任务"));

    UiTheme::SetControlRole(
        create_task_button,
        UiTheme::ControlRole::kPrimary);

    const auto update_name_validation =
        [this,
        task_name_line_edit,
        task_name_error_label,
        create_task_button]() {
        const bool is_valid =
            !task_name_line_edit->
            text().trimmed().isEmpty();

        task_name_error_label->setText(
            is_valid
            ? QString()
            : tr("任务名称为空：无法创建可识别任务。"
                "请输入至少 1 个非空白字符。"));

        task_name_error_label->setVisible(
            !is_valid);

        UiTheme::SetFeedbackState(
            task_name_line_edit,
            is_valid
            ? UiTheme::FeedbackState::kNone
            : UiTheme::FeedbackState::kError);

        UiTheme::SetFeedbackState(
            task_name_error_label,
            is_valid
            ? UiTheme::FeedbackState::kNone
            : UiTheme::FeedbackState::kError);

        create_task_button->setEnabled(
            is_valid);
        };

    connect(
        task_name_line_edit,
        &QLineEdit::textChanged,
        this,
        [update_name_validation](const QString&) {
            update_name_validation();
        });

    connect(
        dialog_button_box,
        &QDialogButtonBox::accepted,
        &task_name_dialog,
        &QDialog::accept);

    connect(
        dialog_button_box,
        &QDialogButtonBox::rejected,
        &task_name_dialog,
        &QDialog::reject);

    dialog_layout->addWidget(task_name_label);
    dialog_layout->addWidget(task_name_line_edit);
    dialog_layout->addWidget(task_name_error_label);
    dialog_layout->addWidget(dialog_button_box);

    update_name_validation();
    task_name_line_edit->setFocus();

    if (task_name_dialog.exec() !=
        QDialog::Accepted) {
        return;
    }

    const QString task_name =
        task_name_line_edit->text().trimmed();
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
    RestoreSeed47State();
    RestoreBatchDefaults();
    has_active_task_ = true;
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
    if (is_sampling_busy_ || Seed47Busy()) return;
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
        QMessageBox::warning(
            this,
            tr("打开工程失败"),
            error_message);

        AppendLog(
            tr("[任务][错误] 工程读取失败；路径=%1；原因=%2")
            .arg(
                QDir::toNativeSeparators(
                    absolute_path),
                error_message));

        statusBar()->showMessage(
            tr("打开工程失败：文件无法读取"),
            5000);

        return;
    }

    // 在替换当前任务前验证所有引用文件。
    if (!ValidateTaskReferences(
        &next_state,
        &error_message)) {
        QMessageBox::warning(
            this,
            tr("打开工程失败"),
            error_message);

        AppendLog(
            tr("[任务][错误] 工程引用校验失败；路径=%1；原因=%2")
            .arg(
                QDir::toNativeSeparators(
                    absolute_path),
                error_message));

        statusBar()->showMessage(
            tr("打开工程失败：引用文件不可用"),
            5000);

        return;
    }
    // 文件和引用都有效后，再处理当前任务未保存修改。
    if (!MaybeResolveUnsavedReview()) {
        return;
    }
    const bool was_dirty = is_dirty_;
    if (!MaybeContinueWithUnsavedChanges()) {
        return;
    }

    // A successful Save As can replace the selected file, including via an
    // alias. Re-read after any save so we never restore a pre-save snapshot.
    if (was_dirty && !is_dirty_) {
        ValidationTaskState saved_state;
        if (!ReadTaskFile(absolute_path, &saved_state, &error_message) ||
            !ValidateTaskReferences(&saved_state, &error_message)) {
            QMessageBox::warning(this, tr("打开工程失败"), error_message);
            return;
        }
        next_state = std::move(saved_state);
    }

    ValidationTaskState previous_state = task_state_;
    previous_state.current_page_index = task_tab_widget_->currentIndex();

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

        if (rollback_ok) {
            QMessageBox::warning(
                this,
                tr("打开工程失败"),
                message);
        }
        else {
            QMessageBox::critical(
                this,
                tr("打开工程失败"),
                message);
        }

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
    has_active_task_ = true;
    SetDirty(false);

    for (const QString& warning :
        task_state_.compatibility_warnings) {
        AppendLog(
            QStringLiteral("[Compatibility] %1")
            .arg(warning));
    }

    AppendLog(
        tr("[任务] 工程打开成功：%1")
        .arg(
            QDir::toNativeSeparators(
                absolute_path)));

    const auto& warnings = task_state_.compatibility_warnings;
    if (warnings.size() > next_state.compatibility_warnings.size()) {
        statusBar()->showMessage(warnings.at(next_state.compatibility_warnings.size()), 8000);
    } else {
        statusBar()->showMessage(tr("工程打开成功"), 5000);
    }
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
    ValidationTaskState* state_pointer,
    QString* error_message) const {
    if (state_pointer == nullptr) {
        SetTaskParseError(
            error_message,
            tr("Project state output is null."));
        return false;
    }
    ValidationTaskState& state = *state_pointer;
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
        const QString actual_classification_crs =
            test_raster_reader->info()
            .crs_info.normalized_wkt;

        if (!remote_sampling_validator_internal::
                ApplyLegacySampleCrsMigration(
                    actual_classification_crs,
                    &state,
                    error_message)) {
            return false;
        }

        const auto require_same_crs =
            [&actual_classification_crs, error_message](
                const QString& saved_crs,
                const QString& label) {
                    if (saved_crs.trimmed().isEmpty()) {
                        // 兼容第 1～4 版工程文件。
                        return true;
                    }

                    const sampling::CrsValidationResult comparison =
                        sampling::CrsService::Compare(
                            saved_crs,
                            actual_classification_crs);

                    if (!comparison.IsUsable() ||
                        !comparison.is_same) {
                        SetTaskParseError(
                            error_message,
                            QStringLiteral(
                                "%1 与磁盘中当前分类图 CRS 不一致。"
                                "为避免按错误坐标恢复样本，本次打开已取消。")
                            .arg(label));
                        return false;
                    }

                    return true;
            };

        if (!require_same_crs(
            state.classification_crs_wkt,
            tr("工程保存的分类图 CRS")) ||
            !require_same_crs(
                state.study_area_coordinate_crs_wkt,
                tr("工程保存的研究区坐标 CRS")) ||
            (!state.samples.isEmpty() &&
                !require_same_crs(
                    state.sample_coordinate_crs_wkt,
                    tr("工程保存的样本坐标 CRS")))) {
            return false;
        }
        const sampling::RasterExtent& raster_extent =
            test_raster_reader->info().extent;

        for (const sampling::Sample& sample :
            state.samples) {
            const bool inside_raster =
                std::isfinite(sample.x) &&
                std::isfinite(sample.y) &&
                sample.x >= raster_extent.min_x &&
                sample.x <= raster_extent.max_x &&
                sample.y >= raster_extent.min_y &&
                sample.y <= raster_extent.max_y;

            if (!inside_raster) {
                SetTaskParseError(
                    error_message,
                    tr("工程样本 %1 不在当前分类栅格范围内。"
                        "分类图可能已被外部替换，"
                        "本次打开已取消。")
                    .arg(sample.sample_id));
                return false;
            }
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
        for (const sampling::Sample& sample :
            state.samples) {
            if (!test_vector_reader->Contains(
                sample.x,
                sample.y)) {
                SetTaskParseError(
                    error_message,
                    tr("工程样本 %1 不在磁盘中的当前研究区内。"
                        "研究区文件可能已被外部替换，"
                        "本次打开已取消。")
                    .arg(sample.sample_id));
                return false;
            }
        }
    }

    if (state.samples.isEmpty() &&
        !state.sample_path.isEmpty()) {
        if (QFileInfo(state.sample_path).suffix().compare(
                QStringLiteral("csv"),
                Qt::CaseInsensitive) == 0) {
            QVector<sampling::Sample> csv_samples;
            const sampling::OperationResult csv_result =
                sampling::SampleIo::ImportCsv(
                    state.sample_path,
                    &csv_samples);
            QString csv_validation_error;
            if (!csv_result.ok ||
                !remote_sampling_validator_internal::ValidateImportedSamples(
                    csv_samples,
                    &csv_validation_error)) {
                SetTaskParseError(
                    error_message,
                    csv_result.ok
                        ? csv_validation_error
                        : csv_result.message);
                return false;
            }

            const sampling::RasterExtent& raster_extent =
                test_raster_reader->info().extent;
            for (const sampling::Sample& sample : csv_samples) {
                if (!std::isfinite(sample.x) ||
                    !std::isfinite(sample.y) ||
                    sample.x < raster_extent.min_x ||
                    sample.x > raster_extent.max_x ||
                    sample.y < raster_extent.min_y ||
                    sample.y > raster_extent.max_y) {
                    SetTaskParseError(
                        error_message,
                        tr("CSV sample coordinates are outside the classification raster extent."));
                    return false;
                }
            }
            return true;
        }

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

    RestoreBatchDefaults();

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
    task_state_.compatibility_warnings.append(RestoreSeed47State());

    if (task_tab_widget_ != nullptr) {
        const int seed_index = seed47_page_ == nullptr
            ? -1 : task_tab_widget_->indexOf(seed47_page_);
        task_tab_widget_->setCurrentIndex(
            seed_index >= 0 ? seed_index : task_state_.current_page_index);
        if (seed_index >= 0) {
            task_state_.current_page_index = seed_index;
        }
    }

    is_restoring_state_ = false;
    return true;
}

void RemoteSamplingValidator::
ResetTaskUi() {
    ++sampling_generation_;
    SetSamplingBusy(false);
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

    SetMetadataTreeEmptyState(
        classification_metadata_tree_widget_,
        tr("未加载。请点击工具栏“分类图”，"
            "或使用“数据 > 添加分类图”。"));

    SetMetadataTreeEmptyState(
        study_area_metadata_tree_widget_,
        tr("未加载。请先加载分类图，"
            "再点击工具栏“研究区”。"));

    SetMetadataTreeEmptyState(
        sample_metadata_tree_widget_,
        tr("未导入。可在“抽样设计”中生成样本，"
            "或使用“数据 > 导入样本点”。"));

    if (export_sample_points_action_ !=
        nullptr) {
        export_sample_points_action_->
            setEnabled(false);
    }

    if (task_tab_widget_ != nullptr) {
        const QScopedValueRollback<bool> restoring(is_restoring_state_, true);
        const int seed_index = seed47_page_ == nullptr
            ? -1 : task_tab_widget_->indexOf(seed47_page_);
        task_tab_widget_->setCurrentIndex(seed_index >= 0 ? seed_index : 0);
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
    batch_snapshots_.clear();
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
    task_state_.sample_source_crs_wkt.clear();
    task_state_.sample_coordinate_crs_wkt.clear();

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

    SetMetadataTreeEmptyState(
        sample_metadata_tree_widget_,
        tr("当前没有样本。可在“抽样设计”中重新生成，"
            "或使用“数据 > 导入样本点”。"));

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
    task_state_.study_area_source_crs_wkt.clear();
    task_state_.study_area_coordinate_crs_wkt.clear();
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

    SetMetadataTreeEmptyState(
        study_area_metadata_tree_widget_,
        tr("研究区已清理。请重新点击工具栏“研究区”加载。"));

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
