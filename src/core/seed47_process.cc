#include "seed47_process.h"

#include <cmath>
#include <limits>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

namespace sampling {
namespace {

constexpr int kProtocolVersion = 1;
constexpr int kCancelGraceMs = 1200;
constexpr int kMaxProgressLine = 64 * 1024;
constexpr int kStderrTailSize = 16 * 1024;

bool IsNonemptyString(const QJsonValue& value) {
    return value.isString() && !value.toString().trimmed().isEmpty()
        && !value.toString().contains(QChar::Null);
}

bool HasRunIdentity(const QJsonObject& object, const QJsonObject& request) {
    return object.value("protocol_version").toInt() == kProtocolVersion
        && object.value("job_id") == request.value("job_id")
        && object.value("run_id") == request.value("run_id");
}

bool IsInteger(const QJsonValue& value) {
    const double number = value.toDouble(std::numeric_limits<double>::quiet_NaN());
    return std::isfinite(number) && std::trunc(number) == number;
}

bool IsProbability(const QJsonValue& value) {
    const double number = value.toDouble(-1);
    return number >= 0 && number <= 1;
}

// Counts remain exact throughout JSON validation and accumulation.
qint64 ReadCount(const QJsonValue& value, qint64 minimum = 1) {
    const double number = value.toDouble(-1);
    if (number < minimum || number >= 0x1p53 || std::trunc(number) != number) {
        return -1;
    }
    return static_cast<qint64>(number);
}

bool IsFiniteArray(const QJsonValue& value, int size) {
    const QJsonArray array = value.toArray();
    if (array.size() != size) {
        return false;
    }
    for (const QJsonValue item : array) {
        if (!std::isfinite(item.toDouble(std::numeric_limits<double>::quiet_NaN()))) {
            return false;
        }
    }
    return true;
}

bool HasModelMetadata(const QJsonObject& result) {
    const QJsonObject models = result.value("models").toObject();
    const QJsonObject checkpoint = models.value("seed47_checkpoint").toObject();
    const QJsonObject env = result.value("environment").toObject();
    return IsNonemptyString(models.value("b_model_id"))
        && checkpoint.value("seed").toInt() == 47
        && checkpoint.value("training_episodes").toInt() == 30400
        && IsNonemptyString(checkpoint.value("sha256"))
        && IsNonemptyString(env.value("python"))
        && IsNonemptyString(env.value("platform"))
        && IsNonemptyString(env.value("architecture"))
        && !env.value("packages").toObject().isEmpty();
}

QString ValidateSamplingResult(const QJsonObject& result, const QJsonObject& request) {
    const QString operation = request.value("operation").toString();
    const bool sampling = operation == "sample_local" || operation == "sample_gee";
    const QJsonArray points = result.value("points").toArray();
    const QJsonArray layers = result.value("layers").toArray();
    if (points.isEmpty() || layers.isEmpty()) {
        return Seed47Process::tr("结果缺少样点或原抽样层。");
    }

    const QJsonObject grid = result.value("grid").toObject();
    const int width = grid.value("width").toInt();
    const int height = grid.value("height").toInt();
    const qint64 population = ReadCount(grid.value("valid_pixel_count"));
    const QJsonObject risk = result.value("risk_summary").toObject();
    const double min_risk = risk.value("min").toDouble();
    const double max_risk = risk.value("max").toDouble();
    if (sampling && (!HasModelMetadata(result)
        || result.value("budget") != request.value("budget")
        || result.value("seed") != request.value("seed")
        || points.size() != request.value("budget").toInt()
        || width <= 0 || height <= 0 || population <= 0
        || population > qint64(width) * height
        || !IsNonemptyString(grid.value("crs"))
        || !IsFiniteArray(grid.value("transform"), 6)
        || !IsFiniteArray(grid.value("bounds"), 4)
        || !IsProbability(risk.value("min")) || !IsProbability(risk.value("max"))
        || min_risk > max_risk)) {
        return Seed47Process::tr("抽样结果的目标样点数、网格、风险或模型信息无效。");
    }

    QHash<int, int> observed;
    QSet<QString> point_ids;
    QSet<quint64> coordinates;
    QSet<qint64> pixel_indices;
    int rank = 0;
    for (const QJsonValue value : points) {
        ++rank;
        const QJsonObject point = value.toObject();
        const QString id = point.value("point_id").toString();
        const int row = point.value("row").toInt(-1);
        const int col = point.value("col").toInt(-1);
        const int layer = point.value("layer").toInt(-1);
        if (!IsNonemptyString(point.value("point_id"))
            || row < 0 || col < 0 || layer < 0
            || !IsInteger(point.value("product_code")) || !IsProbability(point.value("risk"))) {
            return Seed47Process::tr("第 %1 个样点字段无效。").arg(rank);
        }
        const quint64 coordinate = (quint64(row) << 32) | quint64(col);
        if (point_ids.contains(id) || coordinates.contains(coordinate)) {
            return Seed47Process::tr("结果包含重复的样点编号或坐标。");
        }
        point_ids.insert(id);
        coordinates.insert(coordinate);
        ++observed[layer];

        if (sampling) {
            const qint64 pixel_index = ReadCount(point.value("pixel_index"), 0);
            const double point_risk = point.value("risk").toDouble();
            if (point.value("rank").toInt() != rank || row >= height || col >= width
                || pixel_index < 0 || pixel_index >= population
                || pixel_indices.contains(pixel_index) || point.value("risk_group").toInt(-1) < 0
                || point_risk < min_risk || point_risk > max_risk) {
                return Seed47Process::tr("第 %1 个样点与抽样网格或风险摘要不一致。").arg(rank);
            }
            pixel_indices.insert(pixel_index);
        }
    }

    qint64 total_population = 0;
    for (const QJsonValue value : layers) {
        const QJsonObject layer = value.toObject();
        const int id = layer.value("layer").toInt(-1);
        const qint64 total = ReadCount(layer.value("N_h"));
        const int sample_count = layer.value("n_h").toInt(-1);
        if (id < 0 || sample_count <= 0 || sample_count > total
            || observed.take(id) != sample_count
            || (sampling && total > population - total_population)) {
            return Seed47Process::tr("原抽样层统计与样点不一致。");
        }
        if (sampling) {
            total_population += total;
        }
    }
    if (!observed.isEmpty() || (sampling && total_population != population)) {
        return Seed47Process::tr("样点引用了缺失的原抽样层，或总体像元数不一致。");
    }
    return {};
}

QString ValidateResult(const QJsonObject& result, const QJsonObject& request) {
    if (!HasRunIdentity(result, request)) {
        return Seed47Process::tr("结果的协议版本、任务 ID 或运行 ID 不匹配。");
    }
    if (request.value("operation").toString() == "check_models") {
        return HasModelMetadata(result) ? QString()
            : Seed47Process::tr("模型检查结果缺少模型或运行环境信息。");
    }
    return ValidateSamplingResult(result, request);
}

}  // namespace

Seed47Process::Seed47Process(QObject* parent) : QObject(parent) {
    process_.setProcessChannelMode(QProcess::SeparateChannels);
    stop_timer_.setSingleShot(true);
    connect(&stop_timer_, &QTimer::timeout, &process_, &QProcess::kill);
    auth_timer_.setSingleShot(true);
    auth_timer_.setTimerType(Qt::PreciseTimer);
    auth_timer_.setInterval(5 * 60 * 1000);
    connect(&auth_timer_, &QTimer::timeout, this, [this] {
        if (!active_ || cancel_requested_ || !failure_.isEmpty()) return;
        failure_ = tr("GEE 登录授权等待已超过 5 分钟。请检查默认浏览器，再点击“生成评估样点”重试。");
        RequestStop();
    });
    connect(&process_, &QProcess::readyReadStandardOutput, this, &Seed47Process::ReadStdout);
    connect(&process_, &QProcess::readyReadStandardError, this, &Seed47Process::ReadStderr);
    connect(&process_, &QProcess::errorOccurred, this, &Seed47Process::HandleError);
    connect(&process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
        this, &Seed47Process::HandleExit);
    connect(&process_, &QProcess::started, this, [this] {
        if (cancel_requested_ || !failure_.isEmpty()) {
            RequestStop();
        }
    });
}

Seed47Process::~Seed47Process() {
    // Covers application shutdown paths that bypass the window's close event.
    disconnect(&process_, nullptr, this, nullptr);
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished();
    }
}

QString Seed47Process::Start(const Seed47RunRequest& options) {
    if (active_) {
        return tr("已有评估请求正在运行。");
    }
    const QString operation = options.request.value("operation").toString();
    if (options.request.value("protocol_version").toInt() != kProtocolVersion
        || !IsNonemptyString(options.request.value("job_id"))
        || (operation != "smoke_test" && operation != "check_models"
            && operation != "sample_local" && operation != "sample_gee")) {
        return tr("桌面请求需包含协议版本 1、任务 ID 和受支持的评估操作。");
    }
    if (!QDir::isAbsolutePath(options.python_executable)) {
        return tr("请提供 Python 解释器的绝对路径。");
    }
    if (!QDir::isAbsolutePath(options.worker_script) || !QFileInfo(options.worker_script).isFile()) {
        return tr("找不到评估程序：%1").arg(options.worker_script);
    }
    if (options.runs_root.isEmpty() || !QDir().mkpath(options.runs_root)) {
        return tr("无法创建评估工作目录：%1").arg(options.runs_root);
    }

    const QDir runs(QDir(options.runs_root).absolutePath());
    const QString run_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!runs.mkdir(run_id)) {
        return tr("无法为评估请求 %1 创建独立目录。").arg(run_id);
    }
    const QDir run_dir(runs.filePath(run_id));
    const QString output_dir = run_dir.filePath("output");
    QJsonObject request = options.request;
    request.insert("run_id", run_id);
    request.insert("output_dir", output_dir);

    const QByteArray json = QJsonDocument(request).toJson();
    QSaveFile request_file(run_dir.filePath("request.json"));
    if (!request_file.open(QIODevice::WriteOnly)
        || request_file.write(json) != json.size() || !request_file.commit()) {
        return tr("无法保存评估请求：%1").arg(request_file.errorString());
    }

    request_ = request;
    result_path_ = QDir(output_dir).filePath("result.json");
    stdout_buffer_.clear();
    stderr_tail_.clear();
    failure_.clear();
    terminal_status_.clear();
    failure_hint_.clear();
    last_percent_ = -1;
    cancel_requested_ = false;
    active_ = true;

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("PYTHONIOENCODING", "utf-8");
    process_.setProcessEnvironment(environment);
    process_.setWorkingDirectory(options.working_directory);
    process_.setProgram(options.python_executable);
    process_.setArguments({"-B", "-u", options.worker_script, "--request", request_file.fileName()});
    process_.start();
    return {};
}

void Seed47Process::Cancel() {
    if (active_ && !cancel_requested_) {
        cancel_requested_ = true;
        RequestStop();
    }
}

void Seed47Process::RequestStop() {
    if (process_.state() == QProcess::Running) {
        if (!stop_timer_.isActive()) {
            stop_timer_.start(kCancelGraceMs);
            process_.terminate();
        }
    }
}

void Seed47Process::ReadStdout() {
    const QByteArray bytes = process_.readAllStandardOutput();
    if (!active_ || cancel_requested_ || !failure_.isEmpty()) {
        return;
    }
    stdout_buffer_.append(bytes);
    int offset = 0;
    while (!cancel_requested_ && failure_.isEmpty()) {
        const int newline = stdout_buffer_.indexOf('\n', offset);
        if (newline < 0) {
            break;
        }
        ReadProgressLine(stdout_buffer_.mid(offset, newline - offset));
        offset = newline + 1;
    }
    stdout_buffer_.remove(0, offset);
    if (failure_.isEmpty() && stdout_buffer_.size() > kMaxProgressLine) {
        failure_ = tr("评估进度行过长。");
        RequestStop();
    }
}

void Seed47Process::ReadStderr() {
    const QByteArray bytes = process_.readAllStandardError();
    // GEE libraries can print OAuth URLs and credentials. Only expose structured failure codes.
    if (request_.value("operation").toString() != "sample_gee") {
        stderr_tail_ = (stderr_tail_ + bytes).right(kStderrTailSize);
    }
}

void Seed47Process::ReadProgressLine(const QByteArray& line) {
    if (line.size() > kMaxProgressLine) {
        failure_ = tr("评估进度行过长。");
        RequestStop();
        return;
    }
    const QJsonObject event = QJsonDocument::fromJson(line).object();
    const QString status = event.value("status").toString();
    const int percent = event.value("percent").toInt(-1);
    if (!HasRunIdentity(event, request_) || !IsNonemptyString(event.value("stage"))
        || percent < 0 || percent > 100 || percent < last_percent_
        || !terminal_status_.isEmpty()
        || (status != "running" && status != "succeeded" && status != "failed")
        || (status == "succeeded" && percent != 100)) {
        failure_ = tr("评估进度 JSON 或运行标识无效。");
        RequestStop();
        return;
    }
    if (request_.value("operation").toString() == "sample_gee"
        && status == "running" && event.value("stage").toString() == "gee_auth") {
        if (!auth_timer_.isActive()) auth_timer_.start();
    } else {
        auth_timer_.stop();
    }
    last_percent_ = percent;
    if (status != "running") {
        terminal_status_ = status;
    }
    if (status == "failed") {
        const auto code = event.value("error_code").toString();
        if (code == "invalid_budget") {
            failure_hint_ = tr("目标样点数须覆盖所有非空抽样层，且不能超过有效像元数或模型上限。");
        } else if (code == "invalid_input") {
            failure_hint_ = tr("请检查分类图、产品图例、年份和产品编码是否正确。");
        } else if (code == "missing_weights" || code == "model_package_error") {
            failure_hint_ = tr("评估模型文件缺失或无效，请修复或重新安装程序包。");
        } else if (code == "dependency_error") {
            failure_hint_ = tr("评估运行环境不完整或版本不匹配，请检查安装包。");
        } else if (code == "gee_auth_failed" || code == "gee_initialize_failed") {
            failure_hint_ = tr("GEE 登录状态或项目权限无效，请检查网络、登录状态、项目 ID 和项目权限。");
        } else if (code == "gee_download_failed") {
            failure_hint_ = tr("GEE 下载超时或网络失败，请检查网络后重试。");
        } else if (code == "gee_no_observations") {
            failure_hint_ = tr("有效范围内该年份没有可用光谱观测，请检查区域和年份。");
        } else if (code == "gee_composite_failed" || code == "gee_alignment") {
            failure_hint_ = tr("GEE 光谱合成或返回网格不符合评估范围，请检查区域、年份和项目权限。");
        }
    }
    emit Progress(event);
}

void Seed47Process::HandleError(QProcess::ProcessError error) {
    if (!active_) {
        return;
    }
    if (error == QProcess::FailedToStart) {
        if (cancel_requested_) {
            Complete(Outcome::Cancelled, tr("评估请求已取消。"));
        } else {
            Complete(Outcome::Failed, tr("无法启动 Python 解释器 %1：%2")
                .arg(process_.program(), process_.errorString()));
        }
    } else if (error != QProcess::Crashed && !cancel_requested_ && failure_.isEmpty()) {
        failure_ = tr("与评估程序通信失败：%1").arg(process_.errorString());
        RequestStop();
    }
}

void Seed47Process::HandleExit(int exit_code, QProcess::ExitStatus exit_status) {
    if (!active_) {
        return;
    }
    ReadStdout();
    ReadStderr();
    if (cancel_requested_) {
        Complete(Outcome::Cancelled, tr("评估请求已取消。"));
        return;
    }
    if (failure_.isEmpty() && !stdout_buffer_.isEmpty()) {
        ReadProgressLine(stdout_buffer_);
    }
    if (cancel_requested_) {
        Complete(Outcome::Cancelled, tr("评估请求已取消。"));
    } else if (!failure_.isEmpty()) {
        Complete(Outcome::Failed, failure_);
    } else if (exit_status != QProcess::NormalExit) {
        Complete(Outcome::Failed, tr("评估程序异常退出。"));
    } else if (exit_code != 0) {
        if (request_.value("operation").toString() == "sample_gee") {
            Complete(Outcome::Failed, failure_hint_.isEmpty()
                ? tr("在线评估未完成，请检查运行环境和网络后重试（退出码 %1）。").arg(exit_code)
                : failure_hint_);
            return;
        }
        Complete(Outcome::Failed, failure_hint_.isEmpty()
            ? tr("评估未完成，请查看运行日志（退出码 %1）。").arg(exit_code)
            : failure_hint_ + tr("详情见运行日志。"));
    } else if (terminal_status_ != "succeeded") {
        Complete(Outcome::Failed, tr("评估程序未确认完成。"));
    } else {
        QFile file(result_path_);
        if (!file.open(QIODevice::ReadOnly)) {
            Complete(Outcome::Failed, tr("无法读取评估结果：%1").arg(file.errorString()));
            return;
        }
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        const QString error = document.isObject()
            ? ValidateResult(document.object(), request_) : tr("评估结果 JSON 无效。");
        if (!error.isEmpty()) {
            Complete(Outcome::Failed, error);
            return;
        }
        last_result_ = document.object();
        last_result_path_ = result_path_;
        Complete(Outcome::Succeeded, tr("评估结果已通过校验。"));
    }
}

void Seed47Process::Complete(Outcome outcome, QString message) {
    stop_timer_.stop();
    auth_timer_.stop();
    active_ = false;
    if (outcome == Outcome::Failed && !stderr_tail_.isEmpty()) {
        message += '\n' + QString::fromUtf8(stderr_tail_).trimmed();
    }
    emit Finished(outcome, message);
}

}  // namespace sampling
