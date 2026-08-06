#include "quality_evaluator.h"

#include <algorithm>

namespace sampling {
namespace {

bool IsKnownQualityLevel(QualityLevel quality_level) {
    switch (quality_level) {
        case QualityLevel::kA:
        case QualityLevel::kB:
        case QualityLevel::kC:
        case QualityLevel::kD:
        case QualityLevel::kE:
            return true;
    }
    return false;
}

}  // namespace

QualityAssessment QualityEvaluator::Evaluate(const QualityFactors& factors) {
    int quality_score = 60;
    quality_score += factors.is_very_confident ? 20 : 0;
    quality_score += factors.is_pure_location ? 10 : 0;
    quality_score += factors.has_clear_imagery ? 10 : 0;
    quality_score += factors.has_consistent_evidence ? 10 : 0;
    quality_score -= factors.has_boundary_or_mixed_pixel ? 20 : 0;
    // A note that identifies the same severe defect must not apply the penalty twice.
    quality_score -= (factors.has_severe_issue || factors.has_invalidating_note)
                         ? 30
                         : 0;
    quality_score = std::clamp(quality_score, 0, 100);
    return {quality_score, LevelForScore(quality_score)};
}

QualityLevel QualityEvaluator::LevelForScore(int quality_score) {
    if (quality_score >= 90) {
        return QualityLevel::kA;
    }
    if (quality_score >= 75) {
        return QualityLevel::kB;
    }
    if (quality_score >= 60) {
        return QualityLevel::kC;
    }
    if (quality_score >= 40) {
        return QualityLevel::kD;
    }
    return QualityLevel::kE;
}

OperationResult QualityEvaluator::Apply(
    const QualityFactors& factors,
    Sample* sample,
    QualityAssessment* assessment) {
    if (sample == nullptr) {
        return OperationResult::Fail("Quality sample output is null");
    }
    const QualityAssessment result = Evaluate(factors);
    sample->quality_score = result.quality_score;
    sample->quality_level = result.quality_level;
    sample->is_very_confident = factors.is_very_confident;
    sample->is_pure_location = factors.is_pure_location;
    sample->has_clear_imagery = factors.has_clear_imagery;
    sample->has_consistent_evidence = factors.has_consistent_evidence;
    sample->has_boundary_or_mixed_pixel = factors.has_boundary_or_mixed_pixel;
    sample->has_severe_issue = factors.has_severe_issue;
    if (assessment != nullptr) {
        *assessment = result;
    }
    return OperationResult::Ok("Sample quality calculated successfully");
}

OperationResult QualityEvaluator::SetManualLevel(
    QualityLevel quality_level,
    Sample* sample) {
    if (sample == nullptr) {
        return OperationResult::Fail("Quality sample output is null");
    }
    if (!IsKnownQualityLevel(quality_level)) {
        return OperationResult::Fail("Quality level is invalid");
    }
    sample->quality_level = quality_level;
    return OperationResult::Ok("Sample quality level updated successfully");
}

}  // namespace sampling
