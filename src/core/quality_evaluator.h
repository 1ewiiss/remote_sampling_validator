#ifndef SRC_CORE_QUALITY_EVALUATOR_H_
#define SRC_CORE_QUALITY_EVALUATOR_H_

#include "core_types.h"

namespace sampling {

/** @brief Boolean interpretation evidence used by the deterministic score model. */
struct QualityFactors {
    bool is_very_confident = false;
    bool is_pure_location = false;
    bool has_clear_imagery = false;
    bool has_consistent_evidence = false;
    bool has_boundary_or_mixed_pixel = false;
    bool has_severe_issue = false;
    bool has_invalidating_note = false;
};

/** @brief Clamped 0-100 score and its derived A-E level. */
struct QualityAssessment {
    int quality_score = 60;
    QualityLevel quality_level = QualityLevel::kC;
};

class QualityEvaluator {
public:
    /**
     * @brief Scores interpretation evidence without mutating a sample.
     * @param factors Positive and negative evidence; severe issue and
     *        invalidating note share one penalty and are not double-counted.
     * @return A score clamped to 0-100 and the corresponding A-E level.
     * @thread_safety Reentrant; the function has no shared state.
     */
    static QualityAssessment Evaluate(const QualityFactors& factors);
    /**
     * @brief Maps a numeric score to the configured A-E thresholds.
     * @param quality_score Score to classify; values outside 0-100 are accepted
     *        and classified by the same thresholds.
     * @return A for >=90, B for >=75, C for >=60, D for >=40, otherwise E.
     * @thread_safety Reentrant; the function has no shared state.
     */
    static QualityLevel LevelForScore(int quality_score);
    /**
     * @brief Applies derived quality flags, score and level to a sample.
     * @param factors Interpretation evidence to evaluate.
     * @param sample Receives all persisted evidence flags, score, and level only
     *        on success; must be non-null.
     * @param assessment Optional output replaced only on success.
     * @return Failure with outputs unchanged when @p sample is null; otherwise success.
     * @thread_safety Synchronous and reentrant for independently owned outputs;
     *                do not mutate @p sample concurrently.
     */
    static OperationResult Apply(
        const QualityFactors& factors,
        Sample* sample,
        QualityAssessment* assessment = nullptr);
    /**
     * @brief Overrides a sample's quality level while preserving other review data.
     * @param quality_level Explicit A-E level selected by the reviewer.
     * @param sample Sample to update; must be non-null.
     * @return Success when a known A-E level is stored; invalid levels or a null
     *         sample fail without modifying the sample.
     * @thread_safety Synchronous; callers must serialize access to @p sample.
     */
    static OperationResult SetManualLevel(
        QualityLevel quality_level,
        Sample* sample);
};

}  // namespace sampling

#endif  // SRC_CORE_QUALITY_EVALUATOR_H_
