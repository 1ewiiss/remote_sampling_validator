#ifndef SRC_CORE_QUALITY_EVALUATOR_H_
#define SRC_CORE_QUALITY_EVALUATOR_H_

#include "core_types.h"

namespace sampling {

struct QualityFactors {
    bool is_very_confident = false;
    bool is_pure_location = false;
    bool has_clear_imagery = false;
    bool has_consistent_evidence = false;
    bool has_boundary_or_mixed_pixel = false;
    bool has_severe_issue = false;
    bool has_invalidating_note = false;
};

struct QualityAssessment {
    int quality_score = 60;
    QualityLevel quality_level = QualityLevel::kC;
};

class QualityEvaluator {
public:
    static QualityAssessment Evaluate(const QualityFactors& factors);
    static QualityLevel LevelForScore(int quality_score);
    static OperationResult Apply(
        const QualityFactors& factors,
        Sample* sample,
        QualityAssessment* assessment = nullptr);
    static OperationResult SetManualLevel(
        QualityLevel quality_level,
        Sample* sample);
};

}  // namespace sampling

#endif  // SRC_CORE_QUALITY_EVALUATOR_H_
