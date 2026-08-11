#ifndef SRC_CORE_BATCH_TASK_H_
#define SRC_CORE_BATCH_TASK_H_

namespace sampling {

enum class BatchTaskStatus {
    kQueued,
    kRunning,
    kCompleted,
    kFailed,
    kCancelled,
};

}  // namespace sampling

#endif  // SRC_CORE_BATCH_TASK_H_
