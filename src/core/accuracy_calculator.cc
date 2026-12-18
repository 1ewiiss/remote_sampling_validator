#include "accuracy_calculator.h"

#include <cmath>
#include <limits>
#include <set>
#include <utility>

#include <QMap>

namespace sampling {

bool AccuracyExclusions::Include(const Sample& sample) {
    if (sample.review_status == ReviewStatus::kPending) {
        ++pending_count;
    } else if (sample.ground_truth_label < 0) {
        ++invalid_ground_truth_count;
    } else if (sample.quality_level == QualityLevel::kE) {
        ++quality_e_count;
    } else if (sample.classified_label < 0) {
        ++invalid_classified_label_count;
    } else {
        return true;
    }
    return false;
}

QString AccuracyExclusions::Summary() const {
    return QStringLiteral("排除待确认样本 %1，参考类别无效 %2，质量 E %3，分类值无效 %4")
        .arg(pending_count).arg(invalid_ground_truth_count)
        .arg(quality_e_count).arg(invalid_classified_label_count);
}

namespace {

bool IsEligibleSample(const Sample& sample) {
    return sample.ground_truth_label >= 0
           && sample.review_status != ReviewStatus::kPending
           && sample.quality_level != QualityLevel::kE;
}

}  // namespace

OperationResult AccuracyAccumulator::Add(const Sample& sample) {
    ++total_samples_;
    if (!IsEligibleSample(sample)) {
        return OperationResult::Ok();
    }
    if (sample.classified_label < 0) {
        return OperationResult::Fail(
            QString("Confirmed sample %1 has an invalid classified label")
                .arg(sample.sample_id));
    }
    classes_.insert(sample.ground_truth_label);
    classes_.insert(sample.classified_label);
    ++confusion_counts_[
        std::make_pair(sample.ground_truth_label, sample.classified_label)];
    ++confirmed_samples_;
    return OperationResult::Ok();
}

OperationResult AccuracyAccumulator::Finalize(AccuracyReport* report) const {
    return Finalize(report, {});
}

OperationResult AccuracyAccumulator::Finalize(
    AccuracyReport* report,
    const std::function<bool()>& cancellation) const {
    if (report == nullptr) {
        return OperationResult::Fail("Accuracy report output is null");
    }
    if (confirmed_samples_ == 0) {
        return OperationResult::Fail(
            "No confirmed samples with valid ground-truth labels were found");
    }

    AccuracyReport next_report = *report;
    next_report.total_samples = total_samples_;
    next_report.confirmed_samples = confirmed_samples_;
    next_report.class_list.clear();
    next_report.confusion_matrix.clear();
    next_report.user_accuracy.clear();
    next_report.producer_accuracy.clear();
    next_report.overall_accuracy = 0.0;
    next_report.kappa = 0.0;
    next_report.generate_time = QDateTime::currentDateTimeUtc();

    QMap<int, int> class_indexes;
    for (int class_label : classes_) {
        if (cancellation && cancellation()) {
            return OperationResult::Fail("Accuracy calculation cancelled");
        }
        class_indexes.insert(class_label, next_report.class_list.size());
        next_report.class_list.push_back(class_label);
    }
    const int class_count = next_report.class_list.size();
    next_report.confusion_matrix =
        QVector<QVector<int>>(class_count, QVector<int>(class_count, 0));
    for (const auto& count : confusion_counts_) {
        if (cancellation && cancellation()) {
            return OperationResult::Fail("Accuracy calculation cancelled");
        }
        const int row = class_indexes.value(count.first.first);
        const int column = class_indexes.value(count.first.second);
        next_report.confusion_matrix[row][column] = count.second;
    }

    QVector<long long> row_totals(class_count, 0);
    QVector<long long> column_totals(class_count, 0);
    long long diagonal_total = 0;
    for (int row = 0; row < class_count; ++row) {
        if (cancellation && cancellation()) {
            return OperationResult::Fail("Accuracy calculation cancelled");
        }
        for (int column = 0; column < class_count; ++column) {
            const int count = next_report.confusion_matrix[row][column];
            row_totals[row] += count;
            column_totals[column] += count;
            if (row == column) {
                diagonal_total += count;
            }
        }
    }

    const long double sample_count =
        static_cast<long double>(confirmed_samples_);
    next_report.overall_accuracy = static_cast<double>(
        static_cast<long double>(diagonal_total) / sample_count);
    long double expected_numerator = 0.0L;
    for (int index = 0; index < class_count; ++index) {
        if (cancellation && cancellation()) {
            return OperationResult::Fail("Accuracy calculation cancelled");
        }
        const int class_label = next_report.class_list[index];
        const int diagonal = next_report.confusion_matrix[index][index];
        next_report.user_accuracy.insert(
            class_label,
            column_totals[index] == 0
                ? 0.0
                : static_cast<double>(diagonal)
                      / static_cast<double>(column_totals[index]));
        next_report.producer_accuracy.insert(
            class_label,
            row_totals[index] == 0
                ? 0.0
                : static_cast<double>(diagonal)
                      / static_cast<double>(row_totals[index]));
        expected_numerator += static_cast<long double>(row_totals[index])
                              * static_cast<long double>(column_totals[index]);
    }
    const long double expected_agreement =
        expected_numerator / (sample_count * sample_count);
    const long double denominator = 1.0L - expected_agreement;
    if (std::abs(denominator) > std::numeric_limits<long double>::epsilon()) {
        next_report.kappa = static_cast<double>(
            (static_cast<long double>(next_report.overall_accuracy)
             - expected_agreement)
            / denominator);
    }
    if (cancellation && cancellation()) {
        return OperationResult::Fail("Accuracy calculation cancelled");
    }
    *report = std::move(next_report);
    return OperationResult::Ok("Accuracy metrics calculated successfully");
}

OperationResult AccuracyCalculator::Calculate(
    const QVector<Sample>& samples,
    AccuracyReport* report) {
    return Calculate(samples, report, {});
}

OperationResult AccuracyCalculator::Calculate(
    const QVector<Sample>& samples,
    AccuracyReport* report,
    const std::function<bool()>& cancellation) {
    if (report == nullptr) {
        return OperationResult::Fail("Accuracy report output is null");
    }
    AccuracyAccumulator accumulator;
    for (const Sample& sample : samples) {
        if (cancellation && cancellation()) {
            return OperationResult::Fail("Accuracy calculation cancelled");
        }
        const OperationResult add_result = accumulator.Add(sample);
        if (!add_result.ok) {
            return add_result;
        }
    }
    AccuracyReport next_report = *report;
    const OperationResult finalize_result =
        accumulator.Finalize(&next_report, cancellation);
    if (!finalize_result.ok) {
        return finalize_result;
    }
    if (cancellation && cancellation()) {
        return OperationResult::Fail("Accuracy calculation cancelled");
    }
    *report = std::move(next_report);
    return finalize_result;
}

}  // namespace sampling
