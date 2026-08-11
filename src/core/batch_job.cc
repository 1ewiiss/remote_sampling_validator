#include "batch_job.h"

namespace sampling {

BatchCancellationToken::BatchCancellationToken()
    : cancelled_(std::make_shared<std::atomic_bool>(false)) {}

void BatchCancellationToken::Cancel() const {
    cancelled_->store(true, std::memory_order_release);
}

bool BatchCancellationToken::IsCancelled() const {
    return cancelled_->load(std::memory_order_acquire);
}

bool IsValidTransition(BatchJobStatus from, BatchJobStatus to) {
    switch (from) {
        case BatchJobStatus::kQueued:
            return to == BatchJobStatus::kRunning
                   || to == BatchJobStatus::kFailed
                   || to == BatchJobStatus::kCancelled;
        case BatchJobStatus::kRunning:
            return to == BatchJobStatus::kCompleted
                   || to == BatchJobStatus::kFailed
                   || to == BatchJobStatus::kCancelled;
        case BatchJobStatus::kCompleted:
        case BatchJobStatus::kFailed:
        case BatchJobStatus::kCancelled:
            return false;
    }
    return false;
}

}  // namespace sampling
