#ifndef SRC_CORE_ACCURACY_CALCULATOR_H_
#define SRC_CORE_ACCURACY_CALCULATOR_H_

#include <functional>
#include <map>
#include <set>
#include <utility>

#include <QVector>

#include "core_types.h"

namespace sampling {

// Report entry points classify each excluded record exactly once before
// passing eligible records to the strict accumulator.
struct AccuracyExclusions {
    int pending_count = 0;
    int invalid_ground_truth_count = 0;
    int quality_e_count = 0;
    int invalid_classified_label_count = 0;

    bool Include(const Sample& sample);
    QString Summary() const;
};

/**
 * @brief Incrementally accumulates accuracy counts without retaining samples.
 *
 * Pending rows, negative ground-truth labels, and quality-E rows count toward
 * total input rows but are excluded from confusion metrics. Finalize replaces
 * the caller's metric fields only on success.
 */
class AccuracyAccumulator {
public:
    /** @brief Adds one sample to the running counters. */
    OperationResult Add(const Sample& sample);
    /** @brief Builds a complete report from the accumulated counters. */
    OperationResult Finalize(AccuracyReport* report) const;
    /** @brief Builds a report while cooperatively observing cancellation. */
    OperationResult Finalize(
        AccuracyReport* report,
        const std::function<bool()>& cancellation) const;

private:
    int total_samples_ = 0;
    int confirmed_samples_ = 0;
    std::set<int> classes_;
    std::map<std::pair<int, int>, int> confusion_counts_;
};

class AccuracyCalculator {
public:
    /**
     * @brief Builds confusion-matrix and agreement metrics from reviewed samples.
     * @param samples Source samples. Pending rows, negative ground-truth labels,
     *        and quality-E rows are excluded; an eligible row with a negative
     *        classified label fails the calculation.
     * @param report Existing task metadata is preserved and metric fields are
     *        replaced only when calculation succeeds; must be non-null.
     * @return Success when at least one eligible sample is aggregated, otherwise
     *         a validation error with @p report unchanged.
     * @thread_safety Reentrant when callers do not mutate either argument during
     *                the call; execution is synchronous on the calling thread.
     */
    static OperationResult Calculate(
        const QVector<Sample>& samples,
        AccuracyReport* report);

    /**
     * @brief Calculates accuracy while periodically observing cancellation.
     * @param samples Immutable source sample set.
     * @param report Existing task metadata is preserved and metric fields are
     *        replaced only on success; must be non-null.
     * @param cancellation Optional callback returning true to stop without
     *        changing @p report.
     * @return Success, validation failure, or a cancellation failure.
     * @thread_safety The callback and calculation execute synchronously on the
     *                calling thread; inputs must not be mutated concurrently.
     */
    static OperationResult Calculate(
        const QVector<Sample>& samples,
        AccuracyReport* report,
        const std::function<bool()>& cancellation);
};

}  // namespace sampling

#endif  // SRC_CORE_ACCURACY_CALCULATOR_H_
