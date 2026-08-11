#ifndef SRC_CORE_BATCH_JOB_RUNNER_H_
#define SRC_CORE_BATCH_JOB_RUNNER_H_

#include <memory>

#include <QObject>
#include <QVector>

#include "batch_job.h"

namespace sampling {

// Owns one bounded worker pool and translates processor callbacks into queued
// Qt signals. Requests are preflighted as a group before any worker starts.
/**
 * @brief Runs validated GIS requests with bounded worker concurrency.
 *
 * Each worker owns the GDAL/OGR handles it opens. Cancellation is cooperative;
 * progress and terminal results cross to the QObject thread through queued Qt
 * signals. Destruction waits for workers so callbacks cannot target dead UI.
 */
class BatchJobRunner : public QObject {
    Q_OBJECT

public:
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    explicit BatchJobRunner(QObject* parent = nullptr);
    /**
     * @brief Releases resources owned by this instance.
     */
    ~BatchJobRunner() override;

    // Changes the dispatch limit. Values outside the supported range are
    // clamped so callers cannot accidentally create an unbounded worker pool.
    /**
     * @brief Updates maximum concurrency and its dependent state.
     */
    void SetMaximumConcurrency(int count);
    /**
     * @brief Submits requested state for asynchronous worker execution.
     */
    void Submit(const QVector<BatchJobRequest>& requests);
    /**
     * @brief Requests cancellation of requested state at the next safe observation point.
     */
    void Cancel(int job_id);
    /**
     * @brief Requests cancellation of all at the next safe observation point.
     */
    void CancelAll();
    /**
     * @brief Waits for for done without processing partial results.
     */
    bool WaitForDone(int milliseconds);
    /**
     * @brief Reports whether is running is currently true.
     */
    bool IsRunning() const;

signals:
    /**
     * @brief Emits worker progress through Qt queued delivery to the receiver thread.
     */
    void JobProgress(const BatchProgress& progress);
    /**
     * @brief Emits one terminal result through Qt queued delivery to the receiver thread.
     */
    void JobFinished(const BatchJobResult& result);
    /**
     * @brief Emits after every submitted job reaches a terminal state.
     */
    void AllFinished();

private:
    class Private;
    std::unique_ptr<Private> d_;
};

}  // namespace sampling

#endif  // SRC_CORE_BATCH_JOB_RUNNER_H_
