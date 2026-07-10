#include "core_types.h"

namespace sampling {

OperationResult OperationResult::Ok(const QString& message) {
    return {true, message};
}

OperationResult OperationResult::Fail(const QString& message) {
    return {false, message};
}

QString SamplingMethodToString(SamplingMethod method) {
    switch (method) {
        case SamplingMethod::kSimpleRandom:
            return "simple_random";
        case SamplingMethod::kSystematic:
            return "systematic";
        case SamplingMethod::kStratified:
            return "stratified";
        case SamplingMethod::kCluster:
            return "cluster";
        case SamplingMethod::kUnknown:
        default:
            return "unknown";
    }
}

SamplingMethod SamplingMethodFromString(const QString& text) {
    if (text == "simple_random") {
        return SamplingMethod::kSimpleRandom;
    }
    if (text == "systematic") {
        return SamplingMethod::kSystematic;
    }
    if (text == "stratified") {
        return SamplingMethod::kStratified;
    }
    if (text == "cluster") {
        return SamplingMethod::kCluster;
    }
    return SamplingMethod::kUnknown;
}

QString ReviewStatusToString(ReviewStatus status) {
    switch (status) {
        case ReviewStatus::kAccepted:
            return "Accepted";
        case ReviewStatus::kRejected:
            return "Rejected";
        case ReviewStatus::kUncertain:
            return "Uncertain";
        case ReviewStatus::kPending:
        default:
            return "Pending";
    }
}

ReviewStatus ReviewStatusFromString(const QString& text) {
    if (text == "Accepted") {
        return ReviewStatus::kAccepted;
    }
    if (text == "Rejected") {
        return ReviewStatus::kRejected;
    }
    if (text == "Uncertain") {
        return ReviewStatus::kUncertain;
    }
    return ReviewStatus::kPending;
}

QString QualityLevelToString(QualityLevel level) {
    switch (level) {
        case QualityLevel::kA:
            return "A";
        case QualityLevel::kB:
            return "B";
        case QualityLevel::kD:
            return "D";
        case QualityLevel::kE:
            return "E";
        case QualityLevel::kC:
        default:
            return "C";
    }
}

QualityLevel QualityLevelFromString(const QString& text) {
    if (text == "A") {
        return QualityLevel::kA;
    }
    if (text == "B") {
        return QualityLevel::kB;
    }
    if (text == "D") {
        return QualityLevel::kD;
    }
    if (text == "E") {
        return QualityLevel::kE;
    }
    return QualityLevel::kC;
}

}  // namespace sampling

