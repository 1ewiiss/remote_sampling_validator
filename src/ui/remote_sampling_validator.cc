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

	event->accept();
}
