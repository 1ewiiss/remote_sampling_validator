#ifndef SRC_CORE_SEED47_PROCESS_H_
#define SRC_CORE_SEED47_PROCESS_H_

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>

namespace sampling {

struct Seed47RunRequest {
    QString python_executable;
    QString worker_script;
    QString working_directory;
    QString runs_root;
    QJsonObject request;
};

// Owns one worker and publishes only a validated result from a successful run.
class Seed47Process : public QObject {
    Q_OBJECT

public:
    enum class Outcome { Succeeded, Failed, Cancelled };
    Q_ENUM(Outcome)

    explicit Seed47Process(QObject* parent = nullptr);
    ~Seed47Process() override;

    // Returns an empty string if the run was accepted, otherwise a diagnostic.
    QString Start(const Seed47RunRequest& options);
    void Cancel();
    bool IsRunning() const { return active_; }
    const QJsonObject& LastResult() const { return last_result_; }
    const QString& LastResultPath() const { return last_result_path_; }

signals:
    void Progress(const QJsonObject& event);
    void Finished(Outcome outcome, const QString& message);

private:
    void ReadStdout();
    void ReadStderr();
    void ReadProgressLine(const QByteArray& line);
    void HandleError(QProcess::ProcessError error);
    void HandleExit(int exit_code, QProcess::ExitStatus exit_status);
    void RequestStop();
    void Complete(Outcome outcome, QString message);

    QProcess process_;
    QTimer stop_timer_;
    QTimer auth_timer_;
    QJsonObject request_;
    QString result_path_;
    QByteArray stdout_buffer_;
    QByteArray stderr_tail_;
    QString failure_;
    QString terminal_status_;
    QString failure_hint_;
    int last_percent_ = -1;
    bool active_ = false;
    bool cancel_requested_ = false;
    QJsonObject last_result_;
    QString last_result_path_;
};

}  // namespace sampling

#endif  // SRC_CORE_SEED47_PROCESS_H_
