#include "src/ui/remote_sampling_validator.h"
#include "src/core/accuracy_calculator.h"
#include "src/core/batch_sampler.h"
#include "src/core/batch_job_runner.h"
#include "src/core/project_file.h"
#include "src/core/quality_evaluator.h"
#include "src/core/raster_reader.h"
#include "src/core/report_exporter.h"
#include "src/core/sample_io.h"
#include "src/core/sampling_factory.h"
#include "src/core/seed47_process.h"
#include "src/core/vector_reader.h"
#include "src/core/core_types.h"
#include "src/core/environment_checker.h"
#include "ui_remote_sampling_validator.h"
#include "src/ui/map_canvas.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include <QtCore/QJsonObject>
#include <QtCore/QJsonDocument>
#include <QtCore/QFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QString>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStringList>
#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QMetaObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QThread>
#include <QtCore/QList>
#include <QtGui/QCloseEvent>
#include <QtGui/QDesktopServices>
#include <QtGui/QKeySequence>
#include <QtGui/QIntValidator>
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
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QProgressDialog>

namespace {

constexpr char kSeed47ClosePending[] = "seed47ClosePending";

QString FindSeed47File(const char* override_var, const QString& checkout_path) {
	const QString override_path = qEnvironmentVariable(override_var);
	if (!override_path.isEmpty()) {
		return QFileInfo(override_path).absoluteFilePath();
	}
	const QString application_path = QCoreApplication::applicationDirPath();
	for (const QString& start : {application_path, QDir::currentPath()}) {
		QDir directory(start);
		do {
			const QString candidate = directory.absoluteFilePath(checkout_path);
			if (QFileInfo(candidate).isFile()) {
				return candidate;
			}
		} while (directory.cdUp());
	}
	return QDir(application_path).absoluteFilePath(checkout_path);
}

}  // namespace

RemoteSamplingValidator::RemoteSamplingValidator(QWidget* parent)
	: QMainWindow(parent),
	ui_(new Ui::RemoteSamplingValidatorClass()) {
	ui_->setupUi(this);

	qRegisterMetaType<sampling::RasterDisplayData>(
		"sampling::RasterDisplayData");

	qRegisterMetaType<sampling::StudyAreaDisplayData>(
		"sampling::StudyAreaDisplayData");

	connect(
		this,
		&RemoteSamplingValidator::
		StudyAreaLoadRequested,
		this,
		&RemoteSamplingValidator::
		HandleStudyAreaLoadRequested);

	setMinimumSize(800, 420);
	resize(1440, 900);

	CreateActions();
	CreateCentralArea();
	CreateDockWidgets();
	CreateMenus();
	menuBar()->hide();
	new_task_action_->setEnabled(false);
	add_classification_map_action_->setEnabled(false);
	add_study_area_action_->setEnabled(false);
	import_sample_points_action_->setEnabled(false);
	convert_vector_file_action_->setEnabled(false);
	convert_raster_file_action_->setEnabled(false);

	auto* seed47 = new sampling::Seed47Process(this);
	auto* tools_menu = menuBar()->findChild<QMenu*>("tools_menu");
	tools_menu->addSeparator();
	tools_menu->setToolTipsVisible(true);
	auto* run_seed47 = tools_menu->addAction(tr("运行评估请求（JSON）…"));
	run_seed47->setObjectName("action_run_seed47");
	run_seed47->setToolTip(tr("高级工具：选择 JSON 文件运行评估请求。使用 GEE 取数的请求需要联网及项目授权。"));
	run_seed47->setStatusTip(run_seed47->toolTip());
	auto* cancel_seed47 = tools_menu->addAction(tr("取消评估请求"));
	cancel_seed47->setObjectName("action_cancel_seed47");
	cancel_seed47->setToolTip(tr("高级工具：停止从「工具」菜单启动的评估请求。"));
	cancel_seed47->setStatusTip(cancel_seed47->toolTip());
	cancel_seed47->setEnabled(false);
	auto* open_seed47_result = tools_menu->addAction(tr("打开最近一次评估结果（JSON）"));
	open_seed47_result->setObjectName("action_open_seed47_result");
	open_seed47_result->setToolTip(tr("高级工具：用默认应用打开最近一次成功评估的 JSON 结果文件。"));
	open_seed47_result->setStatusTip(open_seed47_result->toolTip());
	open_seed47_result->setEnabled(false);

	connect(run_seed47, &QAction::triggered, this, [this, seed47, run_seed47, cancel_seed47] {
		const QString request_path = QFileDialog::getOpenFileName(
			this, tr("选择评估请求（JSON）"), QString(), tr("JSON 请求 (*.json)"));
		if (request_path.isEmpty()) {
			return;
		}
		QFile request_file(request_path);
		if (!request_file.open(QIODevice::ReadOnly)) {
			const QString message = tr("无法读取评估请求：%1").arg(request_file.errorString());
			AppendLog(message);
			statusBar()->showMessage(message);
			return;
		}
		const QJsonDocument document = QJsonDocument::fromJson(request_file.readAll());
		if (!document.isObject()) {
			const QString message = tr("评估请求必须是 JSON 对象。");
			AppendLog(message);
			statusBar()->showMessage(message);
			return;
		}

		const QString app_data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
		const sampling::Seed47RunRequest options{
			FindSeed47File("SEED47_PYTHON", "out/seed47-python310/python.exe"),
			FindSeed47File("SEED47_WORKER", "python/seed47/worker.py"),
			QFileInfo(request_path).absolutePath(),
			app_data.isEmpty() ? QString() : QDir(app_data).filePath("seed47/runs"),
			document.object(),
		};
		const QString error = seed47->Start(options);
		if (!error.isEmpty()) {
			AppendLog(error);
			statusBar()->showMessage(error);
			return;
		}
		if (seed47->IsRunning()) {
			run_seed47->setEnabled(false);
			cancel_seed47->setEnabled(true);
			statusBar()->showMessage(tr("正在启动评估请求…"));
		}
	});
	connect(cancel_seed47, &QAction::triggered, this, [this, seed47, cancel_seed47] {
		cancel_seed47->setEnabled(false);
		statusBar()->showMessage(tr("正在取消评估请求…"));
		seed47->Cancel();
	});
	connect(open_seed47_result, &QAction::triggered, this, [this, seed47] {
		const QString path = seed47->LastResultPath();
		if (!path.isEmpty() && !QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
			const QString message = tr("无法打开评估结果：%1").arg(path);
			AppendLog(message);
			statusBar()->showMessage(message);
		}
	});
	connect(seed47, &sampling::Seed47Process::Progress, this, [this](const QJsonObject& event) {
		statusBar()->showMessage(tr("%1% · %2")
			.arg(event.value("percent").toInt()).arg(remote_sampling_validator_internal::Seed47ProgressText(event)));
	});
	connect(seed47, &sampling::Seed47Process::Finished, this,
		[this, seed47, run_seed47, cancel_seed47, open_seed47_result](
			sampling::Seed47Process::Outcome outcome, const QString& message) {
			run_seed47->setEnabled(true);
			cancel_seed47->setEnabled(false);
			open_seed47_result->setEnabled(!seed47->LastResultPath().isEmpty());
			statusBar()->showMessage(message.section('\n', 0, 0));
			AppendLog(outcome == sampling::Seed47Process::Outcome::Succeeded
				? tr("%1 %2").arg(message, seed47->LastResultPath()) : message);
			if (property(kSeed47ClosePending).toBool()) {
				QTimer::singleShot(0, this, [this] {
					setProperty(kSeed47ClosePending, false);
					close();
				});
			}
		});

	CreateToolBar();
	InitializeStatusBar();
	statusBar()->hide();
	CheckCoreEnvironment();
	UpdateWindowTitle();

	if (!has_active_task_) {
		task_state_ = ValidationTaskState();
		task_state_.task_name = tr("未命名任务");
		task_state_.current_page_index = task_tab_widget_ == nullptr
			? 0 : task_tab_widget_->currentIndex();
		has_active_task_ = true;
		current_project_path_.clear();
		SetDirty(false);
		RefreshTaskHomePage();
	}
}

RemoteSamplingValidator::~RemoteSamplingValidator() {
	// 为非 closeEvent 路径保留兜底等待，防止工作线程访问已销毁的窗口。
	if (batch_job_runner_ != nullptr) {
		batch_job_runner_->CancelAll();
		batch_job_runner_->WaitForDone(-1);
	}

	delete ui_;
}

void RemoteSamplingValidator::closeEvent(
	QCloseEvent* event) {
	if (event == nullptr) {
		return;
	}

	auto* seed47 = findChild<sampling::Seed47Process*>();
	if (Seed47Busy(true)) {
		event->ignore();
		statusBar()->showMessage(tr("正在处理解译包、工作簿或报告，请等待完成后再关闭。"), 6000);
		return;
	}
	if (is_sampling_busy_) {
		event->ignore();
		statusBar()->showMessage(tr("抽样或统计正在运行，请等待结束后再关闭窗口。"), 5000);
		return;
	}
	if (property(kSeed47ClosePending).toBool()) {
		// The queued close retries after the worker updates the project's dirty state.
		event->ignore();
		return;
	}

	if (close_after_batch_) {
		event->ignore();
		return;
	}
	if (is_batch_running_) {
		const QMessageBox::StandardButton answer =
			QMessageBox::question(
				this,
				tr("批处理仍在运行"),
				tr("当前批处理任务不能立即取消。\n\n"
					"继续退出后，程序将等待当前任务安全结束，"
					"且不会再启动后续排队任务。\n\n"
					"是否继续退出？"),
				QMessageBox::Yes |
				QMessageBox::No,
				QMessageBox::No);

		if (answer != QMessageBox::Yes || is_batch_running_) {
			event->ignore();
			if (answer == QMessageBox::Yes) {
				close_after_batch_ = true;
				HandleCancelBatchTasks();
			}
			return;
		}
	}

	if (!MaybeResolveUnsavedReview()) {
		event->ignore();
		return;
	}

	if (!MaybeContinueWithUnsavedChanges()) {
		event->ignore();
		return;
	}

	// The unsaved-changes prompt runs a nested event loop. Sampling may
	// have transitioned to automatic packaging while it was open.
	if (Seed47Busy(true) || is_sampling_busy_ || is_batch_running_) {
		event->ignore();
		return;
	}
	if (seed47 != nullptr && seed47->IsRunning()) {
		setProperty(kSeed47ClosePending, true);
		event->ignore();
		seed47->Cancel();
		return;
	}
	event->accept();
}
