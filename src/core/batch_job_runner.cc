#include "batch_job_runner.h"

#include <algorithm>
#include <climits>
#include <memory>

#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QQueue>
#include <QRunnable>
#include <QSet>
#include <QThreadPool>
#include <QWaitCondition>

#include "batch_report_generator.h"
#include "batch_sampler.h"
#include "csv_batch_processor.h"
#include "dataset_inspector.h"
#include "gdal_runtime.h"
#include "raster_batch_processor.h"
#include "raster_reader.h"
#include "vector_batch_processor.h"

namespace sampling {
namespace {

BatchJobResult BaseResult(const BatchJobRequest& request) {
    BatchJobResult result;
    result.job_id = request.id;
    result.input_path = request.input_path;
    result.output_path = request.output_path;
    return result;
}

BatchJobResult CancelledResult(const BatchJobRequest& request) {
    BatchJobResult result = BaseResult(request);
    result.status = BatchJobStatus::kCancelled;
    result.error_message = "Batch job cancelled";
    return result;
}

BatchJobResult FailedResult(
    const BatchJobRequest& request,
    const QString& message,
    const QStringList& warnings = {}) {
    BatchJobResult result = BaseResult(request);
    result.status = BatchJobStatus::kFailed;
    result.error_message = message;
    result.warnings = warnings;
    return result;
}

OperationResult ValidateRunnerRequest(
    const BatchJobRequest& request,
    QStringList* warnings) {
    OperationResult result =
        DatasetInspector::ValidateRequest(request, warnings);
    if (!result.ok) {
        return result;
    }
    if (request.operation == BatchOperation::kSample) {
        if (request.dataset_type != BatchDatasetType::kRaster) {
            return OperationResult::Fail(
                "Sampling requires a raster input dataset");
        }
        DatasetInfo roi_info;
        result = DatasetInspector::Inspect(
            request.study_area_path, QString(), &roi_info);
        if (!result.ok || roi_info.type != BatchDatasetType::kVector) {
            return OperationResult::Fail(
                "Sampling requires a readable vector ROI dataset");
        }
        if (request.sampling_method == SamplingMethod::kUnknown) {
            return OperationResult::Fail("Sampling method is invalid");
        }
    }
    if (request.operation == BatchOperation::kAccuracyReport
        && request.dataset_type != BatchDatasetType::kCsv) {
        return OperationResult::Fail(
            "Accuracy reports require a sample CSV input");
    }
    return OperationResult::Ok();
}

BatchJobResult RunImport(
    const BatchJobRequest& request,
    const BatchCancellationToken& cancellation) {
    if (cancellation.IsCancelled()) {
        return CancelledResult(request);
    }
    DatasetInfo info;
    const OperationResult operation = DatasetInspector::Inspect(
        request.input_path, request.source_crs, &info);
    if (!operation.ok) {
        return FailedResult(request, operation.message);
    }
    BatchJobResult result = BaseResult(request);
    result.status = BatchJobStatus::kCompleted;
    result.warnings = info.warnings;
    if (info.type == BatchDatasetType::kRaster) {
        result.processed_count =
            static_cast<qint64>(info.raster_width) * info.raster_height;
    } else {
        result.processed_count = info.feature_or_row_count;
    }
    return cancellation.IsCancelled() ? CancelledResult(request) : result;
}

BatchJobResult RunSampling(
    const BatchJobRequest& request,
    const BatchCancellationToken& cancellation,
    const std::function<void(const BatchProgress&)>& progress) {
    RasterReader reader;
    RasterOpenOptions options;
    options.build_preview = false;
    const OperationResult open_result = reader.Open(request.input_path, options);
    if (!open_result.ok) {
        return FailedResult(request, open_result.message);
    }

    QVector<BatchSamplingTask> tasks;
    const OperationResult operation = BatchSampler::Run(
        &reader,
        {request.study_area_path},
        request.output_path,
        request.sampling_method,
        request.sampling_parameters,
        &tasks,
        cancellation,
        [&](const BatchSamplingTask& task) {
            BatchProgress update;
            update.job_id = request.id;
            update.percent = task.progress;
            update.stage = "Sampling ROI";
            progress(update);
        }, request.approved_outputs);
    if (!tasks.isEmpty()
        && tasks.front().status == BatchTaskStatus::kCompleted) {
        BatchJobResult result = BaseResult(request);
        result.status = BatchJobStatus::kCompleted;
        result.output_path = tasks.front().output_path;
        result.processed_count = tasks.front().sample_count;
        return result;
    }
    if (cancellation.IsCancelled()
        || (!tasks.isEmpty()
            && tasks.front().status == BatchTaskStatus::kCancelled)) {
        return CancelledResult(request);
    }
    if (!operation.ok || tasks.isEmpty()) {
        return FailedResult(request, operation.message);
    }
    return FailedResult(request, tasks.front().error_message);
}

BatchJobResult RunAccuracyReport(
    const BatchJobRequest& request,
    const BatchCancellationToken& cancellation,
    const std::function<void(const BatchProgress&)>& progress) {
    QVector<BatchReportTask> tasks;
    const OperationResult operation = BatchReportGenerator::Run(
        {request.input_path},
        request.output_path,
        &tasks,
        cancellation,
        [&](const BatchReportTask& task) {
            BatchProgress update;
            update.job_id = request.id;
            update.percent = task.progress;
            update.stage = "Generating accuracy report";
            progress(update);
        }, request.approved_outputs);
    if (!tasks.isEmpty()
        && tasks.front().status == BatchTaskStatus::kCompleted) {
        BatchJobResult result = BaseResult(request);
        result.status = BatchJobStatus::kCompleted;
        result.output_path = tasks.front().output_path;
        result.processed_count = tasks.front().total_samples;
        if (!tasks.front().exclusion_summary.isEmpty()) {
            result.warnings.append(tasks.front().exclusion_summary);
        }
        result.skipped_count =
            tasks.front().total_samples - tasks.front().confirmed_samples;
        return result;
    }
    if (cancellation.IsCancelled()
        || (!tasks.isEmpty()
            && tasks.front().status == BatchTaskStatus::kCancelled)) {
        return CancelledResult(request);
    }
    if (!operation.ok || tasks.isEmpty()) {
        return FailedResult(request, operation.message);
    }
    return FailedResult(request, tasks.front().error_message);
}

BatchJobResult Dispatch(
    const BatchJobRequest& request,
    const BatchCancellationToken& cancellation,
    const std::function<void(const BatchProgress&)>& progress) {
    if (cancellation.IsCancelled()) {
        return CancelledResult(request);
    }
    if (request.operation == BatchOperation::kImport) {
        return RunImport(request, cancellation);
    }
    const auto paths = DatasetInspector::ValidateBatchPaths({request});
    if (!paths.ok) return FailedResult(request, paths.message);
    if (request.operation == BatchOperation::kSample) {
        return RunSampling(request, cancellation, progress);
    }
    if (request.operation == BatchOperation::kAccuracyReport) {
        return RunAccuracyReport(request, cancellation, progress);
    }
    if (request.operation != BatchOperation::kClip
        && request.operation != BatchOperation::kReproject
        && request.operation != BatchOperation::kProcess) {
        return FailedResult(request, "Batch operation is unsupported");
    }
    if (request.dataset_type == BatchDatasetType::kRaster) {
        return RasterBatchProcessor::Run(request, cancellation, progress);
    }
    if (request.dataset_type == BatchDatasetType::kVector) {
        return VectorBatchProcessor::Run(request, cancellation, progress);
    }
    if (request.dataset_type == BatchDatasetType::kCsv) {
        return CsvBatchProcessor::Run(request, cancellation, progress);
    }
    return FailedResult(request, "Batch dataset type is unsupported");
}

}  // namespace

class BatchJobRunner::Private {
public:
    struct Job {
        BatchJobRequest request;
        BatchCancellationToken cancellation;
        QStringList preflight_warnings;
    };

    explicit Private(BatchJobRunner* owner) : owner_(owner) {
        pool_.setMaxThreadCount(maximum_concurrency_);
    }

    void PostProgress(const BatchProgress& progress) {
        // Workers never call UI receivers directly; queued delivery transfers
        // value copies to the runner's QObject thread after this call returns.
        QMetaObject::invokeMethod(
            owner_,
            [owner = owner_, progress]() { emit owner->JobProgress(progress); },
            Qt::QueuedConnection);
    }

    void PostFinished(const BatchJobResult& result) {
        QMetaObject::invokeMethod(
            owner_,
            [owner = owner_, result]() { emit owner->JobFinished(result); },
            Qt::QueuedConnection);
    }

    void PostAllFinished() {
        QMetaObject::invokeMethod(
            owner_,
            [owner = owner_]() { emit owner->AllFinished(); },
            Qt::QueuedConnection);
    }

    void StartMore() {
        QVector<std::shared_ptr<Job>> starting;
        {
            // Reserve worker slots while holding the mutex, then start tasks
            // after unlocking so a synchronous pool callback cannot deadlock.
            QMutexLocker lock(&mutex_);
            while (active_workers_ < maximum_concurrency_
                   && !queued_jobs_.isEmpty()) {
                std::shared_ptr<Job> job = queued_jobs_.dequeue();
                ++active_workers_;
                starting.push_back(std::move(job));
            }
        }
        for (const std::shared_ptr<Job>& job : starting) {
            pool_.start(QRunnable::create([this, job]() { Run(job); }));
        }
    }

    void Run(const std::shared_ptr<Job>& job) {
        BatchProgress started;
        started.job_id = job->request.id;
        started.percent = 0;
        started.stage = "Starting batch job";
        PostProgress(started);

        QElapsedTimer timer;
        timer.start();
        BatchJobResult result = Dispatch(
            job->request,
            job->cancellation,
            [this](const BatchProgress& progress) {
                PostProgress(progress);
            });
        result.job_id = job->request.id;
        result.input_path = job->request.input_path;
        if (result.output_path.isEmpty()) {
            result.output_path = job->request.output_path;
        }
        result.elapsed_milliseconds = timer.elapsed();
        for (const QString& warning : job->preflight_warnings) {
            if (!result.warnings.contains(warning)) {
                result.warnings.push_front(warning);
            }
        }
        if (job->cancellation.IsCancelled()
            && result.status != BatchJobStatus::kCompleted) {
            result.status = BatchJobStatus::kCancelled;
            result.error_message = "Batch job cancelled";
        }
        Complete(job, result, true);
    }

    void Complete(
        const std::shared_ptr<Job>& job,
        const BatchJobResult& result,
        bool occupied_worker) {
        bool all_finished = false;
        {
            QMutexLocker lock(&mutex_);
            jobs_.remove(job->request.id);
            if (occupied_worker) {
                --active_workers_;
            }
            --unfinished_jobs_;
            if (unfinished_jobs_ == 0) {
                running_ = false;
                all_finished = true;
                done_.wakeAll();
            }
            // Serialize event posting with completion accounting so the final
            // AllFinished event cannot overtake another job's terminal event.
            PostFinished(result);
            if (all_finished) {
                PostAllFinished();
            }
        }
        if (!all_finished) {
            StartMore();
        }
    }

    BatchJobRunner* owner_ = nullptr;
    mutable QMutex mutex_;
    QWaitCondition done_;
    QThreadPool pool_;
    QQueue<std::shared_ptr<Job>> queued_jobs_;
    QHash<int, std::shared_ptr<Job>> jobs_;
    int maximum_concurrency_ = 1;
    int active_workers_ = 0;
    int unfinished_jobs_ = 0;
    bool running_ = false;
};

BatchJobRunner::BatchJobRunner(QObject* parent)
    : QObject(parent), d_(std::make_unique<Private>(this)) {
    EnsureGdalInitialized();
    qRegisterMetaType<BatchProgress>("sampling::BatchProgress");
    qRegisterMetaType<BatchJobResult>("sampling::BatchJobResult");
}

BatchJobRunner::~BatchJobRunner() {
    CancelAll();
    WaitForDone(-1);
}

void BatchJobRunner::SetMaximumConcurrency(int count) {
    const int clamped = std::max(1, std::min(8, count));
    {
        QMutexLocker lock(&d_->mutex_);
        d_->maximum_concurrency_ = clamped;
        d_->pool_.setMaxThreadCount(clamped);
    }
    d_->StartMore();
}

void BatchJobRunner::Submit(const QVector<BatchJobRequest>& requests) {
    EnsureGdalInitialized();
    QVector<std::shared_ptr<Private::Job>> valid_jobs;
    QVector<QPair<std::shared_ptr<Private::Job>, BatchJobResult>> rejected_jobs;
    const auto paths = DatasetInspector::ValidateBatchPaths(requests);
    QHash<int, int> identifier_counts;
    for (const BatchJobRequest& request : requests) {
        ++identifier_counts[request.id];
    }
    for (const BatchJobRequest& request : requests) {
        auto job = std::make_shared<Private::Job>();
        job->request = EffectiveBatchRequest(request);
        OperationResult validation;
        if (!paths.ok) {
            validation = paths;
        } else if (identifier_counts.value(request.id) != 1) {
            validation = OperationResult::Fail(
                "Batch job identifiers must be unique within a submission");
        } else {
            validation = ValidateRunnerRequest(
                job->request, &job->preflight_warnings);
        }
        if (validation.ok) {
            valid_jobs.push_back(job);
        } else {
            rejected_jobs.push_back({
                job,
                FailedResult(
                    request, validation.message, job->preflight_warnings),
            });
        }
    }

    {
        QMutexLocker lock(&d_->mutex_);
        if (d_->running_) {
            lock.unlock();
            for (const BatchJobRequest& request : requests) {
                d_->PostFinished(FailedResult(
                    request, "Batch runner is already processing a submission"));
            }
            d_->PostAllFinished();
            return;
        }
        d_->running_ = !requests.isEmpty();
        d_->unfinished_jobs_ = requests.size();
        for (const std::shared_ptr<Private::Job>& job : valid_jobs) {
            d_->queued_jobs_.enqueue(job);
            d_->jobs_.insert(job->request.id, job);
        }
    }

    if (requests.isEmpty()) {
        d_->PostAllFinished();
        return;
    }
    d_->StartMore();
    for (const auto& rejected : rejected_jobs) {
        d_->Complete(rejected.first, rejected.second, false);
    }
}

void BatchJobRunner::Cancel(int job_id) {
    QMutexLocker lock(&d_->mutex_);
    const auto iterator = d_->jobs_.constFind(job_id);
    if (iterator != d_->jobs_.constEnd()) {
        iterator.value()->cancellation.Cancel();
    }
}

void BatchJobRunner::CancelAll() {
    QMutexLocker lock(&d_->mutex_);
    for (const std::shared_ptr<Private::Job>& job : d_->jobs_) {
        job->cancellation.Cancel();
    }
}

bool BatchJobRunner::WaitForDone(int milliseconds) {
    QElapsedTimer timer;
    timer.start();
    {
        QMutexLocker lock(&d_->mutex_);
        while (d_->running_) {
            if (milliseconds < 0) {
                d_->done_.wait(&d_->mutex_);
            } else {
                const qint64 remaining = milliseconds - timer.elapsed();
                if (remaining <= 0
                    || !d_->done_.wait(
                        &d_->mutex_, static_cast<unsigned long>(remaining))) {
                    return false;
                }
            }
        }
    }
    const int remaining = milliseconds < 0
                              ? -1
                              : std::max(0, milliseconds - int(timer.elapsed()));
    return d_->pool_.waitForDone(remaining);
}

bool BatchJobRunner::IsRunning() const {
    QMutexLocker lock(&d_->mutex_);
    return d_->running_;
}

}  // namespace sampling
