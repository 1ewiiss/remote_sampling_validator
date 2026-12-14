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

	auto* seed47 = new sampling::Seed47Process(this);
	auto* tools_menu = menuBar()->findChild<QMenu*>("tools_menu");
	tools_menu->addSeparator();
	auto* run_seed47 = tools_menu->addAction(tr("运行 Seed 47 离线请求…"));
	run_seed47->setObjectName("action_run_seed47");
	auto* cancel_seed47 = tools_menu->addAction(tr("取消 Seed 47 运行"));
	cancel_seed47->setObjectName("action_cancel_seed47");
	cancel_seed47->setEnabled(false);
	auto* open_seed47_result = tools_menu->addAction(tr("打开最近一次 Seed 47 结果"));
	open_seed47_result->setObjectName("action_open_seed47_result");
	open_seed47_result->setEnabled(false);

	connect(run_seed47, &QAction::triggered, this, [this, seed47, run_seed47, cancel_seed47] {
		const QString request_path = QFileDialog::getOpenFileName(
			this, tr("选择 Seed 47 请求"), QString(), tr("JSON 请求 (*.json)"));
		if (request_path.isEmpty()) {
			return;
		}
		QFile request_file(request_path);
		if (!request_file.open(QIODevice::ReadOnly)) {
			const QString message = tr("无法读取 Seed 47 请求：%1").arg(request_file.errorString());
			AppendLog(message);
			statusBar()->showMessage(message);
			return;
		}
		const QJsonDocument document = QJsonDocument::fromJson(request_file.readAll());
		if (!document.isObject()) {
			const QString message = tr("Seed 47 请求必须是 JSON 对象。");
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
			statusBar()->showMessage(tr("正在启动 Seed 47…"));
		}
	});
	connect(cancel_seed47, &QAction::triggered, this, [this, seed47, cancel_seed47] {
		cancel_seed47->setEnabled(false);
		statusBar()->showMessage(tr("正在取消 Seed 47…"));
		seed47->Cancel();
	});
	connect(open_seed47_result, &QAction::triggered, this, [this, seed47] {
		const QString path = seed47->LastResultPath();
		if (!path.isEmpty() && !QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
			const QString message = tr("无法打开 Seed 47 结果：%1").arg(path);
			AppendLog(message);
			statusBar()->showMessage(message);
		}
	});
	connect(seed47, &sampling::Seed47Process::Progress, this, [this](const QJsonObject& event) {
		statusBar()->showMessage(tr("Seed 47 进度 %1% · %2")
			.arg(event.value("percent").toInt()).arg(event.value("stage").toString()));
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
	CheckCoreEnvironment();
	UpdateWindowTitle();
}

RemoteSamplingValidator::~RemoteSamplingValidator() {
	// 为非 closeEvent 路径保留兜底等待，防止工作线程访问已销毁的窗口。
	if (batch_job_runner_ != nullptr) {
		batch_job_runner_->CancelAll();
		batch_job_runner_->WaitForDone(-1);
	}

	if (stratum_refresh_thread_.joinable()) {
		stratum_refresh_thread_.join();
	}
	if (cluster_refresh_thread_.joinable()) {
		cluster_refresh_thread_.join();
	}
	if (sample_generation_thread_.joinable()) {
		sample_generation_thread_.join();
	}

	delete ui_;
}

void RemoteSamplingValidator::closeEvent(
	QCloseEvent* event) {
	if (event == nullptr) {
		return;
	}

	auto* seed47 = findChild<sampling::Seed47Process*>();
	if (property(kSeed47ClosePending).toBool()) {
		if (seed47 != nullptr && seed47->IsRunning()) {
			event->ignore();
		} else {
			event->accept();
		}
		return;
	}

	if (batch_job_runner_ != nullptr &&
		batch_job_runner_->IsRunning()) {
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

		if (answer != QMessageBox::Yes) {
			event->ignore();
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
	if (batch_job_runner_ != nullptr &&
		batch_job_runner_->IsRunning()) {
		batch_job_runner_->CancelAll();
		batch_job_runner_->WaitForDone(-1);
	}

	if (seed47 != nullptr && seed47->IsRunning()) {
		setProperty(kSeed47ClosePending, true);
		event->ignore();
		seed47->Cancel();
		return;
	}
	event->accept();
}
