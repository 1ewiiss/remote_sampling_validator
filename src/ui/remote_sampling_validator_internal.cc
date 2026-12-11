#include "src/ui/remote_sampling_validator_internal.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QMap>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QTimer>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>

namespace remote_sampling_validator_internal {

	// 将原 remote_sampling_validator.cc 第 75–2600 行中的
	// 辅助函数实现移动到这里。
	//
	// 原来的：
	// namespace {
	//
	// 改为当前这个有名称的命名空间。
	//
	// 注意不要在这里重复定义已经放到 internal.h 中的：
	// 1. BatchTaskColumn
	// 2. kBatchTaskStatusRole
	// 3. kBatchTaskProgressRole
	// 4. BatchWorkerTask
	// 5. kQualityLocationOrdinary/Pure/BoundaryOrMixed
	// 6. SortableNumericTableWidgetItem
	// 7. AccuracySampleSelection
	//
	// kAccuracyDecimalPlaces、kMinimumTaskFileVersion、
	// kCurrentTaskFileVersion、kTaskFileFormat 可以继续留在本文件。

	QString FormatNumber(double value) {
		return QString::number(
			value,
			'g',
			15);
	}
	QString SelectCsvExportPath(
		QWidget* parent,
		const QString& title,
		const QString& initial_path) {
		QFileDialog dialog(parent);

		dialog.setOption(
			QFileDialog::DontUseNativeDialog,
			true);

		dialog.setObjectName(
			QStringLiteral("csv_export_save_dialog"));

		dialog.setWindowTitle(title);

		dialog.setNameFilter(
			QStringLiteral("CSV (*.csv)"));

		if (!initial_path.isEmpty()) {
			if (QDir(initial_path).exists()) {
				dialog.setDirectory(initial_path);
			}
			else {
				const QFileInfo initial_file(initial_path);

				dialog.setDirectory(
					initial_file.absolutePath());

				dialog.selectFile(
					initial_file.fileName());
			}
		}

		dialog.setAcceptMode(
			QFileDialog::AcceptSave);

		dialog.setFileMode(
			QFileDialog::AnyFile);

		dialog.setDefaultSuffix(
			QStringLiteral("csv"));

		dialog.setWindowModality(
			Qt::WindowModal);

		QTimer::singleShot(
			0,
			&dialog,
			[&dialog]() {
				dialog.raise();
				dialog.activateWindow();
			});

		if (dialog.exec() != QDialog::Accepted) {
			return QString();
		}

		return dialog.selectedFiles().value(0);
	}
	QString FormatLocalDateTime(
		const QDateTime& date_time,
		const QString& invalid_text) {
		if (!date_time.isValid()) {
			return invalid_text;
		}

		const QDateTime local_time =
			date_time.toLocalTime();

		const QDate date = local_time.date();
		const QTime time = local_time.time();

		return QStringLiteral("%1-%2-%3 %4:%5:%6")
			.arg(
				date.year(),
				4,
				10,
				QChar('0'))
			.arg(
				date.month(),
				2,
				10,
				QChar('0'))
			.arg(
				date.day(),
				2,
				10,
				QChar('0'))
			.arg(
				time.hour(),
				2,
				10,
				QChar('0'))
			.arg(
				time.minute(),
				2,
				10,
				QChar('0'))
			.arg(
				time.second(),
				2,
				10,
				QChar('0'));
	}
	bool ValidateGeneratedSamples(
		sampling::SamplingMethod expected_method,
		const QVector<sampling::Sample>& samples,
		QString* error_message) {
		if (error_message != nullptr) {
			error_message->clear();
		}

		const auto fail =
			[error_message](const QString& message) {
			if (error_message != nullptr) {
				*error_message = message;
			}

			return false;
			};

		if (samples.isEmpty()) {
			return fail(
				QStringLiteral(
					"B 返回成功，但样本列表为空。"));
		}

		QSet<int> sample_ids;

		for (int sample_index = 0;
			sample_index < samples.size();
			++sample_index) {
			const sampling::Sample& sample =
				samples.at(sample_index);

			if (sample.sample_id <= 0) {
				return fail(
					QStringLiteral(
						"第 %1 条样本的 sample_id 无效：%2。")
					.arg(sample_index + 1)
					.arg(sample.sample_id));
			}

			if (sample_ids.contains(sample.sample_id)) {
				return fail(
					QStringLiteral(
						"B 返回了重复的 sample_id：%1。")
					.arg(sample.sample_id));
			}

			sample_ids.insert(sample.sample_id);

			if (!std::isfinite(sample.x) ||
				!std::isfinite(sample.y)) {
				return fail(
					QStringLiteral(
						"sample_id=%1 的坐标不是有限数值。")
					.arg(sample.sample_id));
			}

			if (sample.sampling_method !=
				expected_method) {
				return fail(
					QStringLiteral(
						"sample_id=%1 的抽样方法与当前请求不一致；"
						"请求=%2，返回=%3。")
					.arg(sample.sample_id)
					.arg(
						sampling::SamplingMethodToString(
							expected_method))
					.arg(
						sampling::SamplingMethodToString(
							sample.sampling_method)));
			}

			if (sample.classified_label < 0) {
				return fail(
					QStringLiteral(
						"sample_id=%1 没有有效的 classified_label。")
					.arg(sample.sample_id));
			}
		}

		return true;
	}

	bool ValidateImportedSamples(
		const QVector<sampling::Sample>& samples,
		QString* error_message) {
		if (error_message != nullptr) {
			error_message->clear();
		}

		const auto fail =
			[error_message](const QString& message) {
			if (error_message != nullptr) {
				*error_message = message;
			}
			return false;
			};

		if (samples.isEmpty()) {
			return fail(
				QStringLiteral(
					"样本文件没有任何数据记录。"));
		}

		QSet<int> sample_ids;

		for (int index = 0;
			index < samples.size();
			++index) {
			const sampling::Sample& sample =
				samples.at(index);

			if (sample.sample_id <= 0) {
				return fail(
					QStringLiteral(
						"第 %1 条记录的 sample_id 必须大于 0，"
						"当前值为 %2。")
					.arg(index + 1)
					.arg(sample.sample_id));
			}

			if (sample_ids.contains(
				sample.sample_id)) {
				return fail(
					QStringLiteral(
						"sample_id=%1 重复。")
					.arg(sample.sample_id));
			}

			sample_ids.insert(
				sample.sample_id);

			if (!std::isfinite(sample.x) ||
				!std::isfinite(sample.y)) {
				return fail(
					QStringLiteral(
						"sample_id=%1 的坐标不是有限数值。")
					.arg(sample.sample_id));
			}

			if (sample.classified_label < -1 ||
				sample.ground_truth_label < -1) {
				return fail(
					QStringLiteral(
						"sample_id=%1 包含小于 -1 的非法类别值。")
					.arg(sample.sample_id));
			}

			if (sample.review_status !=
				sampling::ReviewStatus::kPending &&
				sample.ground_truth_label < 0) {
				return fail(
					QStringLiteral(
						"sample_id=%1 已确认，"
						"但 ground_truth_label 无效。")
					.arg(sample.sample_id));
			}
		}

		return true;
	}

	constexpr int kAccuracyDecimalPlaces = 4;

	QString FormatAccuracyMetric(double value) {
		if (!std::isfinite(value)) {
			return QStringLiteral("—");
		}

		return QString::number(
			value,
			'f',
			kAccuracyDecimalPlaces);
	}

	QString AccuracyClassDisplayText(
		const sampling::AccuracyReport& report,
		int class_id) {
		const QString class_name =
			report.class_names
			.value(class_id)
			.trimmed();

		if (class_name.isEmpty()) {
			return QString::number(class_id);
		}

		return QStringLiteral("%1（%2）")
			.arg(class_name)
			.arg(class_id);
	}

	QString FormatExtent(
		const sampling::MapExtent& extent) {
		return QStringLiteral(
			"X[%1, %2]，Y[%3, %4]")
			.arg(FormatNumber(extent.min_x))
			.arg(FormatNumber(extent.max_x))
			.arg(FormatNumber(extent.min_y))
			.arg(FormatNumber(extent.max_y));
	}

	constexpr int kMinimumTaskFileVersion = 1;
	constexpr int kCurrentTaskFileVersion = 6;

	const QString kTaskFileFormat =
		QStringLiteral(
			"remote_sampling_validator_task");

	void SetTaskParseError(
		QString* error_message,
		const QString& message) {
		if (error_message != nullptr) {
			*error_message = message;
		}
	}

	bool ReadRequiredInteger(
		const QJsonObject& object,
		const QString& key,
		int* output,
		QString* error_message) {
		if (output == nullptr) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"整数输出指针为空。"));
			return false;
		}

		const QJsonValue value =
			object.value(key);

		if (!value.isDouble()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"字段 %1 必须是整数。")
				.arg(key));
			return false;
		}

		const double number =
			value.toDouble();

		if (!std::isfinite(number) ||
			std::floor(number) != number ||
			number <
			static_cast<double>(
				std::numeric_limits<int>::min()) ||
			number >
			static_cast<double>(
				std::numeric_limits<int>::max())) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"字段 %1 超出整数范围。")
				.arg(key));
			return false;
		}

		*output = static_cast<int>(number);
		return true;
	}
	bool ReadRequiredFiniteDouble(
		const QJsonObject& object,
		const QString& key,
		double* output,
		QString* error_message) {
		if (output == nullptr) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"浮点数输出指针为空。"));
			return false;
		}

		const QJsonValue value =
			object.value(key);

		if (!value.isDouble() ||
			!std::isfinite(value.toDouble())) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"字段 %1 必须是有限数字。")
				.arg(key));
			return false;
		}

		*output = value.toDouble();
		return true;
	}
	bool ReadRequiredString(
		const QJsonObject& object,
		const QString& key,
		QString* output,
		QString* error_message) {
		if (output == nullptr) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"字符串输出指针为空。"));
			return false;
		}

		const QJsonValue value =
			object.value(key);

		if (!value.isString()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"字段 %1 必须是字符串。")
				.arg(key));
			return false;
		}

		*output = value.toString();
		return true;
	}
	bool ReadOptionalBoolean(
		const QJsonObject& object,
		const QString& key,
		bool* output,
		QString* error_message) {
		if (output == nullptr) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"布尔值输出指针为空。"));
			return false;
		}

		const QJsonValue value =
			object.value(key);

		// 旧工程没有这些字段时保留 Sample 默认值。
		if (value.isUndefined()) {
			return true;
		}

		if (!value.isBool()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"字段 %1 必须是布尔值。")
				.arg(key));
			return false;
		}

		*output = value.toBool();
		return true;
	}
	bool ReadCoordinate(
		const QJsonObject& object,
		const QString& key,
		double* output,
		QString* error_message) {
		if (output == nullptr) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"坐标输出指针为空。"));
			return false;
		}

		const QJsonValue value =
			object.value(key);

		if (value.isDouble()) {
			*output = value.toDouble();
			return true;
		}

		// JSON 不支持 NaN/Inf。
		// 保存时用 null 表示无效坐标，
		// 读取后恢复为 NaN，让地图继续跳过它。
		if (value.isNull()) {
			*output =
				std::numeric_limits<double>::
				quiet_NaN();

			return true;
		}

		SetTaskParseError(
			error_message,
			QStringLiteral(
				"字段 %1 必须是数字或 null。")
			.arg(key));

		return false;
	}

	bool ParseSamplingMethod(
		const QString& text,
		sampling::SamplingMethod* output) {
		if (output == nullptr) {
			return false;
		}

		if (text != QStringLiteral("unknown") &&
			text != QStringLiteral("simple_random") &&
			text != QStringLiteral("systematic") &&
			text != QStringLiteral("stratified") &&
			text != QStringLiteral("cluster")) {
			return false;
		}

		*output =
			sampling::SamplingMethodFromString(
				text);

		return true;
	}

	bool ParseReviewStatus(
		const QString& text,
		sampling::ReviewStatus* output) {
		if (output == nullptr) {
			return false;
		}

		if (text != QStringLiteral("Pending") &&
			text != QStringLiteral("Accepted") &&
			text != QStringLiteral("Rejected") &&
			text != QStringLiteral("Uncertain")) {
			return false;
		}

		*output =
			sampling::ReviewStatusFromString(
				text);

		return true;
	}

	bool ParseQualityLevel(
		const QString& text,
		sampling::QualityLevel* output) {
		if (output == nullptr) {
			return false;
		}

		if (text != QStringLiteral("A") &&
			text != QStringLiteral("B") &&
			text != QStringLiteral("C") &&
			text != QStringLiteral("D") &&
			text != QStringLiteral("E")) {
			return false;
		}

		*output =
			sampling::QualityLevelFromString(
				text);

		return true;
	}

	bool IsSampleEligibleForAccuracy(
		const sampling::Sample& sample) {
		return sample.review_status !=
			sampling::ReviewStatus::kPending &&
			sample.ground_truth_label >= 0 &&
			sample.quality_level !=
			sampling::QualityLevel::kE &&
			sample.classified_label >= 0;
	}

	AccuracySampleSelection SelectSamplesForAccuracy(
		const QVector<sampling::Sample>& samples) {
		AccuracySampleSelection selection;
		selection.eligible_samples.reserve(samples.size());

		for (const sampling::Sample& sample : samples) {
			// 排除原因按此顺序统计，保证每个样本只统计一次。
			if (sample.review_status ==
				sampling::ReviewStatus::kPending) {
				++selection.pending_count;
				continue;
			}

			if (sample.ground_truth_label < 0) {
				++selection.invalid_ground_truth_count;
				continue;
			}

			if (sample.quality_level ==
				sampling::QualityLevel::kE) {
				++selection.quality_e_count;
				continue;
			}

			// classified_label 不是任务清单列出的过滤项，
			// 但它是构建混淆矩阵所必需的数据完整性条件。
			if (sample.classified_label < 0) {
				++selection.invalid_classified_label_count;
				continue;
			}

			selection.eligible_samples.append(sample);
		}

		return selection;
	}

	bool ValidateUniqueBatchOutputPaths(
		const QVector<sampling::BatchJobRequest>& requests,
		QString* error_message) {
		QSet<QString> normalized_outputs;
		for (const sampling::BatchJobRequest& request : requests) {
			if (request.output_path.trimmed().isEmpty()) {
				continue;
			}
			QString normalized = QDir::cleanPath(
				QFileInfo(request.output_path).absoluteFilePath());
#ifdef Q_OS_WIN
			normalized = normalized.toCaseFolded();
#endif
			if (normalized_outputs.contains(normalized)) {
				if (error_message != nullptr) {
					*error_message = QStringLiteral(
						"多个批处理任务使用了相同的输出路径：%1")
						.arg(QDir::toNativeSeparators(request.output_path));
				}
				return false;
			}
			normalized_outputs.insert(normalized);
		}
		return true;
	}

	sampling::SamplingMethod ResolveSampleSetSamplingMethod(
		const QVector<sampling::Sample>& samples) {
		if (samples.isEmpty()) {
			return sampling::SamplingMethod::kUnknown;
		}

		const sampling::SamplingMethod first_method =
			samples.first().sampling_method;

		for (const sampling::Sample& sample : samples) {
			if (sample.sampling_method != first_method) {
				return sampling::SamplingMethod::kUnknown;
			}
		}

		return first_method;
	}

	bool HasAccuracyReportData(
		const sampling::AccuracyReport& report) {
		return !report.class_list.isEmpty() &&
			!report.confusion_matrix.isEmpty();
	}

	bool ValidateAccuracyReport(
		const sampling::AccuracyReport& report,
		int expected_sample_count,
		QString* error_message) {
		const int class_count =
			report.class_list.size();

		if (class_count <= 0 ||
			report.confusion_matrix.size() != class_count) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"类别列表为空，或混淆矩阵行数不正确。"));
			return false;
		}

		QVector<int> seen_classes;

		QVector<qint64> row_totals(
			class_count,
			0);

		QVector<qint64> column_totals(
			class_count,
			0);

		qint64 matrix_total = 0;

		for (int row = 0; row < class_count; ++row) {
			const int class_id =
				report.class_list.at(row);
			if (class_id < 0) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"类别列表包含无效负数类别：%1")
					.arg(class_id));
				return false;
			}
			if (seen_classes.contains(class_id)) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"类别列表包含重复类别：%1")
					.arg(class_id));
				return false;
			}

			seen_classes.append(class_id);

			const QVector<int>& matrix_row =
				report.confusion_matrix.at(row);

			if (matrix_row.size() != class_count) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"混淆矩阵不是方阵。"));
				return false;
			}

			for (int column = 0;
				column < class_count;
				++column) {
				const int value =
					matrix_row.at(column);

				if (value < 0) {
					SetTaskParseError(
						error_message,
						QStringLiteral(
							"混淆矩阵包含负数。"));
					return false;
				}

				row_totals[row] += value;
				column_totals[column] += value;
				matrix_total += value;
			}
		}

		if (matrix_total != expected_sample_count) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"混淆矩阵样本总数 %1 与传给 B 的"
					"有效样本数 %2 不一致。")
				.arg(matrix_total)
				.arg(expected_sample_count));
			return false;
		}
		const auto validate_accuracy_map =
			[error_message, &seen_classes](
				const QMap<int, double>& values,
				const QString& field_name) {
					for (auto iterator =
						values.constBegin();
						iterator != values.constEnd();
						++iterator) {
						if (!seen_classes.contains(
							iterator.key())) {
							SetTaskParseError(
								error_message,
								QStringLiteral(
									"%1 包含类别列表之外的类别：%2")
								.arg(field_name)
								.arg(iterator.key()));
							return false;
						}

						const double accuracy =
							iterator.value();

						if (!std::isfinite(accuracy) ||
							accuracy < 0.0 ||
							accuracy > 1.0) {
							SetTaskParseError(
								error_message,
								QStringLiteral(
									"%1 中类别 %2 的精度必须"
									"位于 0 到 1 之间。")
								.arg(field_name)
								.arg(iterator.key()));
							return false;
						}
					}

					return true;
			};

		if (!validate_accuracy_map(
			report.user_accuracy,
			QStringLiteral("user_accuracy")) ||
			!validate_accuracy_map(
				report.producer_accuracy,
				QStringLiteral("producer_accuracy"))) {
			return false;
		}

		for (int index = 0;
			index < class_count;
			++index) {
			const int class_id =
				report.class_list.at(index);

			const bool should_have_user_accuracy =
				column_totals.at(index) > 0;

			const bool should_have_producer_accuracy =
				row_totals.at(index) > 0;

			const bool has_user_accuracy =
				report.user_accuracy.contains(class_id);

			const bool has_producer_accuracy =
				report.producer_accuracy.contains(class_id);

			if (should_have_user_accuracy &&
				!has_user_accuracy) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"类别 %1 的分类结果列非 0，"
						"但缺少用户精度。")
					.arg(class_id));
				return false;
			}

			if (!should_have_user_accuracy &&
				has_user_accuracy &&
				std::abs(
					report.user_accuracy.value(class_id)) >
				std::numeric_limits<double>::epsilon()) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"类别 %1 的分类结果列合计为 0，"
						"用户精度必须缺失或为 0。")
					.arg(class_id));
				return false;
			}

			if (should_have_producer_accuracy &&
				!has_producer_accuracy) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"类别 %1 的真实类别行非 0，"
						"但缺少生产者精度。")
					.arg(class_id));
				return false;
			}

			if (!should_have_producer_accuracy &&
				has_producer_accuracy &&
				std::abs(
					report.producer_accuracy.value(class_id)) >
				std::numeric_limits<double>::epsilon()) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"类别 %1 的真实类别行合计为 0，"
						"生产者精度必须缺失或为 0。")
					.arg(class_id));
				return false;
			}
		}

		for (auto iterator =
			report.class_names.constBegin();
			iterator != report.class_names.constEnd();
			++iterator) {
			if (!seen_classes.contains(
				iterator.key())) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"class_names 包含类别列表之外的类别：%1")
					.arg(iterator.key()));
				return false;
			}
		}
		if (!std::isfinite(report.overall_accuracy) ||
			report.overall_accuracy < 0.0 ||
			report.overall_accuracy > 1.0) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"总体精度必须位于 0 到 1 之间。"));
			return false;
		}

		if (!std::isfinite(report.kappa) ||
			report.kappa < -1.0 ||
			report.kappa > 1.0) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"Kappa 必须位于 -1 到 1 之间。"));
			return false;
		}

		return true;
	}

	QJsonObject SampleToJson(
		const sampling::Sample& sample) {
		QJsonObject object;

		object.insert(
			QStringLiteral("sample_id"),
			sample.sample_id);

		object.insert(
			QStringLiteral("x"),
			std::isfinite(sample.x)
			? QJsonValue(sample.x)
			: QJsonValue());

		object.insert(
			QStringLiteral("y"),
			std::isfinite(sample.y)
			? QJsonValue(sample.y)
			: QJsonValue());

		object.insert(
			QStringLiteral("sampling_method"),
			sampling::SamplingMethodToString(
				sample.sampling_method));

		object.insert(
			QStringLiteral("classified_label"),
			sample.classified_label);

		object.insert(
			QStringLiteral("ground_truth_label"),
			sample.ground_truth_label);

		object.insert(
			QStringLiteral("stratum_id"),
			sample.stratum_id);

		object.insert(
			QStringLiteral("cluster_id"),
			sample.cluster_id);

		object.insert(
			QStringLiteral("review_status"),
			sampling::ReviewStatusToString(
				sample.review_status));

		object.insert(
			QStringLiteral("quality_level"),
			sampling::QualityLevelToString(
				sample.quality_level));

		object.insert(
			QStringLiteral("quality_score"),
			sample.quality_score);

		object.insert(
			QStringLiteral("is_very_confident"),
			sample.is_very_confident);

		object.insert(
			QStringLiteral("is_pure_location"),
			sample.is_pure_location);

		object.insert(
			QStringLiteral("has_clear_imagery"),
			sample.has_clear_imagery);

		object.insert(
			QStringLiteral("has_consistent_evidence"),
			sample.has_consistent_evidence);

		object.insert(
			QStringLiteral("has_boundary_or_mixed_pixel"),
			sample.has_boundary_or_mixed_pixel);

		object.insert(
			QStringLiteral("has_severe_issue"),
			sample.has_severe_issue);

		object.insert(
			QStringLiteral("note"),
			sample.note);

		return object;
	}

	QJsonObject ReviewRecordToJson(
		const sampling::ReviewRecord& record) {
		QJsonObject object;

		object.insert(
			QStringLiteral("sample_id"),
			record.sample_id);

		object.insert(
			QStringLiteral("old_label"),
			record.old_label);

		object.insert(
			QStringLiteral("new_label"),
			record.new_label);

		object.insert(
			QStringLiteral("review_status"),
			sampling::ReviewStatusToString(
				record.review_status));

		object.insert(
			QStringLiteral("quality_level"),
			sampling::QualityLevelToString(
				record.quality_level));

		object.insert(
			QStringLiteral("reviewer"),
			record.reviewer);

		object.insert(
			QStringLiteral("review_time"),
			record.review_time.toUTC().toString(
				Qt::ISODateWithMs));

		object.insert(
			QStringLiteral("note"),
			record.note);

		return object;
	}

	bool SampleFromJson(
		const QJsonValue& value,
		sampling::Sample* output,
		QString* error_message) {
		if (output == nullptr ||
			!value.isObject()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"samples 中存在无效对象。"));
			return false;
		}

		const QJsonObject object =
			value.toObject();

		sampling::Sample sample;

		QString sampling_method_text;
		QString review_status_text;
		QString quality_level_text;

		if (!ReadRequiredInteger(
			object,
			QStringLiteral("sample_id"),
			&sample.sample_id,
			error_message) ||
			!ReadCoordinate(
				object,
				QStringLiteral("x"),
				&sample.x,
				error_message) ||
			!ReadCoordinate(
				object,
				QStringLiteral("y"),
				&sample.y,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("sampling_method"),
				&sampling_method_text,
				error_message) ||
			!ReadRequiredInteger(
				object,
				QStringLiteral("classified_label"),
				&sample.classified_label,
				error_message) ||
			!ReadRequiredInteger(
				object,
				QStringLiteral("ground_truth_label"),
				&sample.ground_truth_label,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("stratum_id"),
				&sample.stratum_id,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("cluster_id"),
				&sample.cluster_id,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("review_status"),
				&review_status_text,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("quality_level"),
				&quality_level_text,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("note"),
				&sample.note,
				error_message)) {
			return false;
		}

		if (!ParseSamplingMethod(
			sampling_method_text,
			&sample.sampling_method)) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"sampling_method 值无效：%1")
				.arg(sampling_method_text));
			return false;
		}

		if (!ParseReviewStatus(
			review_status_text,
			&sample.review_status)) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"review_status 值无效：%1")
				.arg(review_status_text));
			return false;
		}

		if (!ParseQualityLevel(
			quality_level_text,
			&sample.quality_level)) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"quality_level 值无效：%1")
				.arg(quality_level_text));
			return false;
		}

		if (object.contains(
			QStringLiteral("quality_score")) &&
			(!ReadRequiredInteger(
				object,
				QStringLiteral("quality_score"),
				&sample.quality_score,
				error_message) ||
				sample.quality_score < 0 ||
				sample.quality_score > 100)) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"quality_score must be between 0 and 100."));
			return false;
		}
		if (!ReadOptionalBoolean(
			object,
			QStringLiteral("is_very_confident"),
			&sample.is_very_confident,
			error_message) ||
			!ReadOptionalBoolean(
				object,
				QStringLiteral("is_pure_location"),
				&sample.is_pure_location,
				error_message) ||
			!ReadOptionalBoolean(
				object,
				QStringLiteral("has_clear_imagery"),
				&sample.has_clear_imagery,
				error_message) ||
			!ReadOptionalBoolean(
				object,
				QStringLiteral("has_consistent_evidence"),
				&sample.has_consistent_evidence,
				error_message) ||
			!ReadOptionalBoolean(
				object,
				QStringLiteral("has_boundary_or_mixed_pixel"),
				&sample.has_boundary_or_mixed_pixel,
				error_message) ||
			!ReadOptionalBoolean(
				object,
				QStringLiteral("has_severe_issue"),
				&sample.has_severe_issue,
				error_message)) {
			return false;
		}

		*output = std::move(sample);
		return true;
	}

	bool ReviewRecordFromJson(
		const QJsonValue& value,
		sampling::ReviewRecord* output,
		QString* error_message) {
		if (output == nullptr ||
			!value.isObject()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"review_records 中存在无效对象。"));
			return false;
		}

		const QJsonObject object =
			value.toObject();

		sampling::ReviewRecord record;

		QString review_status_text;
		QString quality_level_text;
		QString review_time_text;

		if (!ReadRequiredInteger(
			object,
			QStringLiteral("sample_id"),
			&record.sample_id,
			error_message) ||
			!ReadRequiredInteger(
				object,
				QStringLiteral("old_label"),
				&record.old_label,
				error_message) ||
			!ReadRequiredInteger(
				object,
				QStringLiteral("new_label"),
				&record.new_label,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("review_status"),
				&review_status_text,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("quality_level"),
				&quality_level_text,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("reviewer"),
				&record.reviewer,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("review_time"),
				&review_time_text,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("note"),
				&record.note,
				error_message)) {
			return false;
		}

		if (!ParseReviewStatus(
			review_status_text,
			&record.review_status)) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"确认记录 review_status 无效：%1")
				.arg(review_status_text));
			return false;
		}

		if (!ParseQualityLevel(
			quality_level_text,
			&record.quality_level)) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"确认记录 quality_level 无效：%1")
				.arg(quality_level_text));
			return false;
		}

		record.review_time =
			QDateTime::fromString(
				review_time_text,
				Qt::ISODateWithMs);

		if (!record.review_time.isValid()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"确认记录 review_time 无效。"));
			return false;
		}

		*output = std::move(record);
		return true;
	}
	QJsonObject AccuracyReportToJson(
		const sampling::AccuracyReport& report) {
		QJsonObject object;

		object.insert(
			QStringLiteral("task_name"),
			report.task_name);

		object.insert(
			QStringLiteral("raster_path"),
			report.raster_path);

		object.insert(
			QStringLiteral("roi_path"),
			report.roi_path);

		object.insert(
			QStringLiteral("sampling_method"),
			sampling::SamplingMethodToString(
				report.sampling_method));

		object.insert(
			QStringLiteral("total_samples"),
			report.total_samples);

		object.insert(
			QStringLiteral("confirmed_samples"),
			report.confirmed_samples);

		QJsonArray class_list_array;

		for (int class_id : report.class_list) {
			class_list_array.append(class_id);
		}

		object.insert(
			QStringLiteral("class_list"),
			class_list_array);

		QJsonObject class_names_object;

		for (auto iterator =
			report.class_names.constBegin();
			iterator != report.class_names.constEnd();
			++iterator) {
			class_names_object.insert(
				QString::number(iterator.key()),
				iterator.value());
		}

		object.insert(
			QStringLiteral("class_names"),
			class_names_object);

		QJsonArray matrix_array;

		for (const QVector<int>& matrix_row :
			report.confusion_matrix) {
			QJsonArray row_array;

			for (int value : matrix_row) {
				row_array.append(value);
			}

			matrix_array.append(row_array);
		}

		object.insert(
			QStringLiteral("confusion_matrix"),
			matrix_array);

		const auto accuracy_map_to_json =
			[](const QMap<int, double>& values) {
			QJsonObject json_object;

			for (auto iterator =
				values.constBegin();
				iterator != values.constEnd();
				++iterator) {
				if (std::isfinite(
					iterator.value())) {
					json_object.insert(
						QString::number(
							iterator.key()),
						iterator.value());
				}
			}

			return json_object;
			};

		object.insert(
			QStringLiteral("user_accuracy"),
			accuracy_map_to_json(
				report.user_accuracy));

		object.insert(
			QStringLiteral("producer_accuracy"),
			accuracy_map_to_json(
				report.producer_accuracy));

		object.insert(
			QStringLiteral("overall_accuracy"),
			report.overall_accuracy);

		object.insert(
			QStringLiteral("kappa"),
			report.kappa);

		object.insert(
			QStringLiteral("generate_time"),
			report.generate_time
			.toUTC()
			.toString(Qt::ISODateWithMs));

		return object;
	}
	bool AccuracyMapFromJson(
		const QJsonValue& value,
		const QString& field_name,
		QMap<int, double>* output,
		QString* error_message) {
		if (output == nullptr ||
			!value.isObject()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"精度报告字段 %1 必须是对象。")
				.arg(field_name));
			return false;
		}

		const QJsonObject object =
			value.toObject();

		for (auto iterator = object.constBegin();
			iterator != object.constEnd();
			++iterator) {
			bool class_ok = false;

			const int class_id =
				iterator.key().toInt(
					&class_ok);

			if (!class_ok ||
				!iterator.value().isDouble() ||
				!std::isfinite(
					iterator.value().toDouble())) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"精度报告字段 %1 包含"
						"无效类别或数值。")
					.arg(field_name));
				return false;
			}

			const double accuracy =
				iterator.value().toDouble();

			if (accuracy < 0.0 ||
				accuracy > 1.0) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"精度报告字段 %1 的值"
						"必须在 0 到 1 之间。")
					.arg(field_name));
				return false;
			}

			output->insert(
				class_id,
				accuracy);
		}

		return true;
	}
	bool AccuracyReportFromJson(
		const QJsonValue& value,
		sampling::AccuracyReport* output,
		QString* error_message) {
		if (output == nullptr ||
			!value.isObject()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"accuracy_report 必须是对象。"));
			return false;
		}

		const QJsonObject object =
			value.toObject();

		sampling::AccuracyReport report;
		QString sampling_method_text;
		QString generate_time_text;

		if (!ReadRequiredString(
			object,
			QStringLiteral("task_name"),
			&report.task_name,
			error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("raster_path"),
				&report.raster_path,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("roi_path"),
				&report.roi_path,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("sampling_method"),
				&sampling_method_text,
				error_message) ||
			!ReadRequiredInteger(
				object,
				QStringLiteral("total_samples"),
				&report.total_samples,
				error_message) ||
			!ReadRequiredInteger(
				object,
				QStringLiteral("confirmed_samples"),
				&report.confirmed_samples,
				error_message) ||
			!ReadRequiredFiniteDouble(
				object,
				QStringLiteral("overall_accuracy"),
				&report.overall_accuracy,
				error_message) ||
			!ReadRequiredFiniteDouble(
				object,
				QStringLiteral("kappa"),
				&report.kappa,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("generate_time"),
				&generate_time_text,
				error_message)) {
			return false;
		}

		if (!ParseSamplingMethod(
			sampling_method_text,
			&report.sampling_method)) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"精度报告 sampling_method 无效。"));
			return false;
		}

		if (report.total_samples < 0 ||
			report.confirmed_samples < 0 ||
			report.confirmed_samples >
			report.total_samples) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"精度报告样本数量无效。"));
			return false;
		}

		if (report.overall_accuracy < 0.0 ||
			report.overall_accuracy > 1.0 ||
			report.kappa < -1.0 ||
			report.kappa > 1.0) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"总体精度或 Kappa 超出有效范围。"));
			return false;
		}

		report.generate_time =
			QDateTime::fromString(
				generate_time_text,
				Qt::ISODateWithMs);

		if (!report.generate_time.isValid()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"精度报告 generate_time 无效。"));
			return false;
		}

		const QJsonValue class_list_value =
			object.value(
				QStringLiteral("class_list"));

		if (!class_list_value.isArray()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"精度报告 class_list 必须是数组。"));
			return false;
		}

		for (const QJsonValue& class_value :
			class_list_value.toArray()) {
			QJsonObject wrapper;
			wrapper.insert(
				QStringLiteral("class_id"),
				class_value);

			int class_id = 0;

			if (!ReadRequiredInteger(
				wrapper,
				QStringLiteral("class_id"),
				&class_id,
				error_message)) {
				return false;
			}

			report.class_list.append(class_id);
		}

		const QJsonValue matrix_value =
			object.value(
				QStringLiteral(
					"confusion_matrix"));

		if (!matrix_value.isArray()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"精度报告 confusion_matrix "
					"必须是数组。"));
			return false;
		}

		for (const QJsonValue& row_value :
			matrix_value.toArray()) {
			if (!row_value.isArray()) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"混淆矩阵行必须是数组。"));
				return false;
			}

			QVector<int> matrix_row;

			for (const QJsonValue& cell_value :
				row_value.toArray()) {
				QJsonObject wrapper;
				wrapper.insert(
					QStringLiteral("matrix_value"),
					cell_value);

				int matrix_cell = 0;

				if (!ReadRequiredInteger(
					wrapper,
					QStringLiteral("matrix_value"),
					&matrix_cell,
					error_message)) {
					return false;
				}

				matrix_row.append(matrix_cell);
			}

			report.confusion_matrix.append(
				std::move(matrix_row));
		}

		if (!AccuracyMapFromJson(
			object.value(
				QStringLiteral(
					"user_accuracy")),
			QStringLiteral("user_accuracy"),
			&report.user_accuracy,
			error_message) ||
			!AccuracyMapFromJson(
				object.value(
					QStringLiteral(
						"producer_accuracy")),
				QStringLiteral(
					"producer_accuracy"),
				&report.producer_accuracy,
				error_message)) {
			return false;
		}

		const QJsonValue class_names_value =
			object.value(
				QStringLiteral("class_names"));

		if (!class_names_value.isUndefined()) {
			if (!class_names_value.isObject()) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"精度报告 class_names "
						"必须是对象。"));
				return false;
			}

			const QJsonObject class_names_object =
				class_names_value.toObject();

			for (auto iterator =
				class_names_object.constBegin();
				iterator !=
				class_names_object.constEnd();
				++iterator) {
				bool class_ok = false;

				const int class_id =
					iterator.key().toInt(
						&class_ok);

				if (!class_ok ||
					!iterator.value().isString()) {
					SetTaskParseError(
						error_message,
						QStringLiteral(
							"class_names 包含无效数据。"));
					return false;
				}

				report.class_names.insert(
					class_id,
					iterator.value().toString());
			}
		}

		if (!ValidateAccuracyReport(
			report,
			report.confirmed_samples,
			error_message)) {
			return false;
		}

		*output = std::move(report);
		return true;
	}
	QJsonObject SamplingDesignStateToJson(
		const SamplingDesignState& state) {
		QJsonObject object;

		object.insert(
			QStringLiteral("method"),
			sampling::SamplingMethodToString(
				state.method));

		object.insert(
			QStringLiteral("simple_random_sample_count"),
			state.simple_random_sample_count);

		object.insert(
			QStringLiteral("simple_random_seed"),
			state.simple_random_seed);

		object.insert(
			QStringLiteral("systematic_x_spacing"),
			state.systematic_x_spacing);

		object.insert(
			QStringLiteral("systematic_y_spacing"),
			state.systematic_y_spacing);

		object.insert(
			QStringLiteral("systematic_random_start"),
			state.systematic_random_start);

		object.insert(
			QStringLiteral("systematic_seed"),
			state.systematic_seed);

		object.insert(
			QStringLiteral("stratification_source"),
			state.stratification_source ==
			sampling::StratificationSource::
			kClassificationMap
			? QStringLiteral("classification_map")
			: QStringLiteral("external_layer"));

		object.insert(
			QStringLiteral("stratification_layer_path"),
			state.stratification_layer_path);

		object.insert(
			QStringLiteral("stratification_field"),
			state.stratification_field);

		object.insert(
			QStringLiteral("allocation_method"),
			state.allocation_method ==
			sampling::AllocationMethod::
			kProportional
			? QStringLiteral("proportional")
			: QStringLiteral("equal"));

		object.insert(
			QStringLiteral("stratified_sample_count"),
			state.stratified_sample_count);

		object.insert(
			QStringLiteral("cluster_layer_path"),
			state.cluster_layer_path);

		object.insert(
			QStringLiteral("cluster_id_field"),
			state.cluster_id_field);

		object.insert(
			QStringLiteral("cluster_count"),
			state.cluster_count);

		object.insert(
			QStringLiteral("samples_per_cluster"),
			state.samples_per_cluster);

		return object;
	}

	bool SamplingDesignStateFromJson(
		const QJsonValue& value,
		SamplingDesignState* output,
		QString* error_message) {
		if (output == nullptr ||
			!value.isObject()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"sampling_design 必须是对象。"));
			return false;
		}

		const QJsonObject object =
			value.toObject();

		SamplingDesignState state;

		QString method_text;
		QString source_text;
		QString allocation_text;

		if (!ReadRequiredString(
			object,
			QStringLiteral("method"),
			&method_text,
			error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral(
					"simple_random_sample_count"),
				&state.simple_random_sample_count,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("simple_random_seed"),
				&state.simple_random_seed,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral(
					"systematic_x_spacing"),
				&state.systematic_x_spacing,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral(
					"systematic_y_spacing"),
				&state.systematic_y_spacing,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("systematic_seed"),
				&state.systematic_seed,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral(
					"stratification_source"),
				&source_text,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral(
					"stratification_layer_path"),
				&state.stratification_layer_path,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral(
					"stratification_field"),
				&state.stratification_field,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("allocation_method"),
				&allocation_text,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral(
					"stratified_sample_count"),
				&state.stratified_sample_count,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("cluster_layer_path"),
				&state.cluster_layer_path,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("cluster_id_field"),
				&state.cluster_id_field,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral("cluster_count"),
				&state.cluster_count,
				error_message) ||
			!ReadRequiredString(
				object,
				QStringLiteral(
					"samples_per_cluster"),
				&state.samples_per_cluster,
				error_message)) {
			return false;
		}

		const QJsonValue random_start_value =
			object.value(
				QStringLiteral(
					"systematic_random_start"));

		if (!random_start_value.isBool()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"systematic_random_start "
					"必须是布尔值。"));
			return false;
		}

		state.systematic_random_start =
			random_start_value.toBool();

		state.method =
			sampling::SamplingMethodFromString(
				method_text);

		if (state.method ==
			sampling::SamplingMethod::kUnknown) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"sampling_design.method 无效。"));
			return false;
		}

		if (source_text ==
			QStringLiteral("classification_map")) {
			state.stratification_source =
				sampling::StratificationSource::
				kClassificationMap;
		}
		else if (
			source_text ==
			QStringLiteral("external_layer")) {
			state.stratification_source =
				sampling::StratificationSource::
				kExternalLayer;
		}
		else {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"stratification_source 无效。"));
			return false;
		}

		if (allocation_text ==
			QStringLiteral("proportional")) {
			state.allocation_method =
				sampling::AllocationMethod::
				kProportional;
		}
		else if (
			allocation_text ==
			QStringLiteral("equal")) {
			state.allocation_method =
				sampling::AllocationMethod::kEqual;
		}
		else {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"allocation_method 无效。"));
			return false;
		}

		*output = std::move(state);
		return true;
	}

	QJsonObject TaskStateToJson(
		const ValidationTaskState& state) {
		QJsonObject paths;
		paths.insert(
			QStringLiteral("classification_map"),
			state.classification_map_path);
		paths.insert(
			QStringLiteral("study_area"),
			state.study_area_path);
		paths.insert(
			QStringLiteral("samples"),
			state.sample_path);
		paths.insert(
			QStringLiteral("report"),
			state.report_path);
		QJsonObject crs;

		crs.insert(
			QStringLiteral("classification"),
			state.classification_crs_wkt);

		crs.insert(
			QStringLiteral("study_area_source"),
			state.study_area_source_crs_wkt);

		crs.insert(
			QStringLiteral("study_area_coordinates"),
			state.study_area_coordinate_crs_wkt);

		crs.insert(
			QStringLiteral("sample_source"),
			state.sample_source_crs_wkt);

		crs.insert(
			QStringLiteral("sample_coordinates"),
			state.sample_coordinate_crs_wkt);
		QJsonObject layer_visibility;
		layer_visibility.insert(
			QStringLiteral("classification_map"),
			state.classification_layer_visible);
		layer_visibility.insert(
			QStringLiteral("study_area"),
			state.study_area_layer_visible);
		layer_visibility.insert(
			QStringLiteral("samples"),
			state.sample_layer_visible);

		QJsonArray samples_array;

		for (const sampling::Sample& sample :
			state.samples) {
			samples_array.append(
				SampleToJson(sample));
		}

		QJsonArray review_records_array;

		for (const sampling::ReviewRecord& record :
			state.review_records) {
			review_records_array.append(
				ReviewRecordToJson(record));
		}
		QJsonObject root;
		root.insert(
			QStringLiteral("format"),
			kTaskFileFormat);
		root.insert(
			QStringLiteral("version"),
			kCurrentTaskFileVersion);
		root.insert(
			QStringLiteral("task_name"),
			state.task_name);
		root.insert(
			QStringLiteral("paths"),
			paths);
		root.insert(
			QStringLiteral("layer_visibility"),
			layer_visibility);
		root.insert(
			QStringLiteral("current_page_index"),
			state.current_page_index);

		root.insert(
			QStringLiteral("sampling_design"),
			SamplingDesignStateToJson(
				state.sampling_design));

		QJsonObject batch_defaults;
		batch_defaults.insert(
			QStringLiteral("operation"),
			state.batch_defaults.operation);
		batch_defaults.insert(
			QStringLiteral("dataset_type"),
			state.batch_defaults.dataset_type);
		batch_defaults.insert(
			QStringLiteral("source_crs"),
			state.batch_defaults.source_crs);
		batch_defaults.insert(
			QStringLiteral("target_crs"),
			state.batch_defaults.target_crs);
		batch_defaults.insert(
			QStringLiteral("clip_mode"),
			state.batch_defaults.clip_mode);
		batch_defaults.insert(
			QStringLiteral("study_area"),
			state.batch_defaults.study_area_path);
		batch_defaults.insert(
			QStringLiteral("output_directory"),
			state.batch_defaults.output_directory);
		batch_defaults.insert(
			QStringLiteral("concurrency"),
			state.batch_defaults.concurrency);
		batch_defaults.insert(
			QStringLiteral("resampling"),
			state.batch_defaults.resampling);
		root.insert(
			QStringLiteral("batch_defaults"),
			batch_defaults);

		root.insert(
			QStringLiteral("samples"),
			samples_array);

		root.insert(
			QStringLiteral("review_records"),
			review_records_array);

		root.insert(
			QStringLiteral(
				"has_valid_accuracy_report"),
			state.has_valid_accuracy_report);

		root.insert(
			QStringLiteral("accuracy_report"),
			HasAccuracyReportData(
				state.accuracy_report)
			? QJsonValue(
				AccuracyReportToJson(
					state.accuracy_report))
			: QJsonValue(QJsonValue::Null));
		root.insert(
			QStringLiteral("crs"),
			crs);

		if (!state.seed47.isEmpty()) {
			root.insert(QStringLiteral("seed47"), state.seed47);
		}
		return root;
	}

	bool TaskStateFromJson(
		const QJsonObject& root,
		ValidationTaskState* output,
		QString* error_message) {
		if (output == nullptr) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"工程状态输出为空。"));
			return false;
		}

		const QJsonValue format_value =
			root.value(
				QStringLiteral("format"));

		if (!format_value.isString() ||
			format_value.toString() !=
			kTaskFileFormat) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"不是本软件支持的工程文件。"));
			return false;
		}

		const QJsonValue version_value =
			root.value(
				QStringLiteral("version"));

		if (!version_value.isDouble()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"工程文件版本无效。"));
			return false;
		}

		const double version_number =
			version_value.toDouble();

		if (std::floor(version_number) !=
			version_number) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"工程文件版本必须是整数。"));
			return false;
		}

		const int task_file_version =
			static_cast<int>(
				version_number);

		if (task_file_version <
			kMinimumTaskFileVersion ||
			task_file_version >
			kCurrentTaskFileVersion) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"工程文件版本不受支持。"));
			return false;
		}

		const QJsonValue task_name_value =
			root.value(
				QStringLiteral("task_name"));

		if (!task_name_value.isString() ||
			task_name_value
			.toString()
			.trimmed()
			.isEmpty()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"工程文件缺少有效任务名。"));
			return false;
		}

		const QJsonValue paths_value =
			root.value(
				QStringLiteral("paths"));

		if (!paths_value.isObject()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"工程文件缺少 paths 对象。"));
			return false;
		}

		const QJsonValue visibility_value =
			root.value(
				QStringLiteral(
					"layer_visibility"));

		if (!visibility_value.isObject()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"工程文件缺少 layer_visibility 对象。"));
			return false;
		}

		const QJsonObject paths =
			paths_value.toObject();

		const QJsonObject visibility =
			visibility_value.toObject();

		const auto read_string =
			[error_message](
				const QJsonObject& object,
				const QString& key,
				QString* value) {
					const QJsonValue json_value =
						object.value(key);

					if (!json_value.isString()) {
						SetTaskParseError(
							error_message,
							QStringLiteral(
								"字段 %1 必须是字符串。")
							.arg(key));
						return false;
					}

					*value =
						json_value.toString();
					return true;
			};

		const auto read_bool =
			[error_message](
				const QJsonObject& object,
				const QString& key,
				bool* value) {
					const QJsonValue json_value =
						object.value(key);

					if (!json_value.isBool()) {
						SetTaskParseError(
							error_message,
							QStringLiteral(
								"字段 %1 必须是布尔值。")
							.arg(key));
						return false;
					}

					*value =
						json_value.toBool();
					return true;
			};

		ValidationTaskState next_state;
		next_state.task_name =
			task_name_value
			.toString()
			.trimmed();

		if (task_file_version >= 3) {
			if (!SamplingDesignStateFromJson(
				root.value(
					QStringLiteral(
						"sampling_design")),
				&next_state.sampling_design,
				error_message)) {
				return false;
			}
		}
		const QJsonValue batch_defaults_value =
			root.value(QStringLiteral("batch_defaults"));
		if (task_file_version >= 6 &&
			batch_defaults_value.isUndefined()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"Project version 6 is missing batch_defaults."));
			return false;
		}
		if (!batch_defaults_value.isUndefined()) {
			if (!batch_defaults_value.isObject()) {
				SetTaskParseError(
					error_message,
					QStringLiteral("batch_defaults must be an object."));
				return false;
			}
			const QJsonObject batch_defaults =
				batch_defaults_value.toObject();
			BatchDefaultsState parsed;
			if (!ReadRequiredInteger(
					batch_defaults, QStringLiteral("operation"),
					&parsed.operation, error_message) ||
				!ReadRequiredInteger(
					batch_defaults, QStringLiteral("dataset_type"),
					&parsed.dataset_type, error_message) ||
				!ReadRequiredString(
					batch_defaults, QStringLiteral("source_crs"),
					&parsed.source_crs, error_message) ||
				!ReadRequiredString(
					batch_defaults, QStringLiteral("target_crs"),
					&parsed.target_crs, error_message) ||
				!ReadRequiredInteger(
					batch_defaults, QStringLiteral("clip_mode"),
					&parsed.clip_mode, error_message) ||
				!ReadRequiredString(
					batch_defaults, QStringLiteral("study_area"),
					&parsed.study_area_path, error_message) ||
				!ReadRequiredString(
					batch_defaults, QStringLiteral("output_directory"),
					&parsed.output_directory, error_message) ||
				!ReadRequiredInteger(
					batch_defaults, QStringLiteral("concurrency"),
					&parsed.concurrency, error_message) ||
				!ReadRequiredInteger(
					batch_defaults, QStringLiteral("resampling"),
					&parsed.resampling, error_message)) {
				return false;
			}
			if (parsed.operation < static_cast<int>(sampling::BatchOperation::kImport) ||
				parsed.operation > static_cast<int>(sampling::BatchOperation::kAccuracyReport) ||
				parsed.dataset_type < static_cast<int>(sampling::BatchDatasetType::kRaster) ||
				parsed.dataset_type > static_cast<int>(sampling::BatchDatasetType::kCsv) ||
				parsed.clip_mode < static_cast<int>(sampling::BatchClipMode::kNone) ||
				parsed.clip_mode > static_cast<int>(sampling::BatchClipMode::kMatchedStudyArea) ||
				parsed.concurrency < 1 || parsed.concurrency > 8 ||
				parsed.resampling < static_cast<int>(sampling::RasterResampling::kNearest) ||
				parsed.resampling > static_cast<int>(sampling::RasterResampling::kCubic)) {
				SetTaskParseError(
					error_message,
					QStringLiteral("batch_defaults contains an out-of-range value."));
				return false;
			}
			next_state.batch_defaults = std::move(parsed);
		}
		if (task_file_version >= 5) {
			const QJsonValue crs_value =
				root.value(
					QStringLiteral("crs"));

			if (!crs_value.isObject()) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"第 5 版工程缺少 crs 对象。"));
				return false;
			}

			const QJsonObject crs =
				crs_value.toObject();

			if (!read_string(
				crs,
				QStringLiteral("classification"),
				&next_state.classification_crs_wkt) ||
				!read_string(
					crs,
					QStringLiteral("study_area_source"),
					&next_state.study_area_source_crs_wkt) ||
				!read_string(
					crs,
					QStringLiteral("study_area_coordinates"),
					&next_state.study_area_coordinate_crs_wkt) ||
				!read_string(
					crs,
					QStringLiteral("sample_source"),
					&next_state.sample_source_crs_wkt) ||
				!read_string(
					crs,
					QStringLiteral("sample_coordinates"),
					&next_state.sample_coordinate_crs_wkt)) {
				return false;
			}
		}
		if (!read_string(
			paths,
			QStringLiteral(
				"classification_map"),
			&next_state
			.classification_map_path) ||
			!read_string(
				paths,
				QStringLiteral("study_area"),
				&next_state.study_area_path) ||
			!read_string(
				paths,
				QStringLiteral("samples"),
				&next_state.sample_path) ||
			!read_string(
				paths,
				QStringLiteral("report"),
				&next_state.report_path)) {
			return false;
		}

		if (!read_bool(
			visibility,
			QStringLiteral(
				"classification_map"),
			&next_state
			.classification_layer_visible) ||
			!read_bool(
				visibility,
				QStringLiteral("study_area"),
				&next_state
				.study_area_layer_visible) ||
			!read_bool(
				visibility,
				QStringLiteral("samples"),
				&next_state
				.sample_layer_visible)) {
			return false;
		}

		const QJsonValue page_value =
			root.value(
				QStringLiteral(
					"current_page_index"));

		if (!page_value.isDouble()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"current_page_index 必须是整数。"));
			return false;
		}

		const int page_index =
			page_value.toInt(-1);

		if (page_index < 0 ||
			page_value.toDouble() !=
			static_cast<double>(
				page_index)) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"current_page_index 无效。"));
			return false;
		}

		next_state.current_page_index =
			page_index;

		if (task_file_version >= 2) {
			const QJsonValue samples_value =
				root.value(
					QStringLiteral("samples"));

			const QJsonValue records_value =
				root.value(
					QStringLiteral("review_records"));

			if (!samples_value.isArray() ||
				!records_value.isArray()) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"第 2 版工程缺少 samples 或 "
						"review_records 数组。"));
				return false;
			}

			const QJsonArray samples_array =
				samples_value.toArray();

			next_state.samples.reserve(
				samples_array.size());

			for (const QJsonValue& sample_value :
				samples_array) {
				sampling::Sample sample;

				if (!SampleFromJson(
					sample_value,
					&sample,
					error_message)) {
					return false;
				}

				next_state.samples.append(
					std::move(sample));
			}

			const QJsonArray records_array =
				records_value.toArray();

			next_state.review_records.reserve(
				records_array.size());

			for (const QJsonValue& record_value :
				records_array) {
				sampling::ReviewRecord record;

				if (!ReviewRecordFromJson(
					record_value,
					&record,
					error_message)) {
					return false;
				}

				next_state.review_records.append(
					std::move(record));
			}
		}

		QSet<int> sample_ids;

		for (const sampling::Sample& sample :
			next_state.samples) {
			if (sample.sample_id <= 0) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"工程包含无效 sample_id：%1。")
					.arg(sample.sample_id));
				return false;
			}

			if (sample_ids.contains(
				sample.sample_id)) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"工程包含重复 sample_id：%1。")
					.arg(sample.sample_id));
				return false;
			}

			sample_ids.insert(
				sample.sample_id);
		}

		for (const sampling::ReviewRecord& record :
			next_state.review_records) {
			if (!sample_ids.contains(
				record.sample_id)) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"确认记录引用了不存在的 sample_id：%1。")
					.arg(record.sample_id));
				return false;
			}
		}

		if (task_file_version >= 4) {
			const QJsonValue valid_value =
				root.value(
					QStringLiteral(
						"has_valid_accuracy_report"));

			const QJsonValue report_value =
				root.value(
					QStringLiteral(
						"accuracy_report"));

			if (!valid_value.isBool()) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"第 4 版工程缺少有效的 "
						"has_valid_accuracy_report。"));
				return false;
			}

			next_state.has_valid_accuracy_report =
				valid_value.toBool();

			if (report_value.isNull()) {
				if (next_state
					.has_valid_accuracy_report) {
					SetTaskParseError(
						error_message,
						QStringLiteral(
							"工程把精度报告标记为有效，"
							"但没有报告数据。"));
					return false;
				}
			}
			else {
				if (!AccuracyReportFromJson(
					report_value,
					&next_state.accuracy_report,
					error_message)) {
					return false;
				}

				if (!ValidateAccuracyReport(
					next_state.accuracy_report,
					next_state.accuracy_report
					.confirmed_samples,
					error_message)) {
					return false;
				}

				if (next_state
					.has_valid_accuracy_report) {
					const AccuracySampleSelection
						selection =
						SelectSamplesForAccuracy(
							next_state.samples);

					if (next_state.accuracy_report.task_name !=
						next_state.task_name ||
						next_state.accuracy_report.raster_path !=
						next_state.classification_map_path ||
						next_state.accuracy_report.roi_path !=
						next_state.study_area_path ||
						next_state.accuracy_report.sampling_method !=
						ResolveSampleSetSamplingMethod(
							next_state.samples) ||
						next_state.accuracy_report.total_samples !=
						next_state.samples.size() ||
						next_state.accuracy_report.confirmed_samples !=
						selection.eligible_samples.size()) {
						SetTaskParseError(
							error_message,
							QStringLiteral(
								"有效精度报告与工程中的任务元数据"
								"或当前样本状态不一致。"));
						return false;
					}
				}
			}
		}
		if (task_file_version >= 5) {
			if (!next_state.classification_map_path.isEmpty() &&
				next_state.classification_crs_wkt
				.trimmed().isEmpty()) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"第 5 版工程包含分类图，"
						"但没有保存分类图 CRS。"));
				return false;
			}

			if (!next_state.study_area_path.isEmpty() &&
				(next_state.study_area_source_crs_wkt
					.trimmed().isEmpty() ||
					next_state.study_area_coordinate_crs_wkt
					.trimmed().isEmpty())) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"第 5 版工程的研究区 CRS 状态不完整。"));
				return false;
			}

			if (!next_state.samples.isEmpty() &&
				(next_state.sample_source_crs_wkt
					.trimmed().isEmpty() ||
					next_state.sample_coordinate_crs_wkt
					.trimmed().isEmpty())) {
				SetTaskParseError(
					error_message,
					QStringLiteral(
						"第 5 版工程包含样本，"
						"但样本源 CRS 或当前坐标 CRS 不完整。"));
				return false;
			}
		}
		if (task_file_version < 5 &&
			(!next_state.sample_path.isEmpty() ||
			 !next_state.samples.isEmpty())) {
			next_state.legacy_sample_crs_assumed = true;
			next_state.compatibility_warnings.append(
				QStringLiteral(
					"Legacy project version 1-4 did not store sample CRS; "
					"sample coordinates are interpreted in the "
					"classification raster CRS."));
		}

		const QJsonValue seed47 = root.value(QStringLiteral("seed47"));
		if (!seed47.isUndefined()) {
			const QString error = ValidateSeed47Project(seed47);
			if (!error.isEmpty()) {
				SetTaskParseError(error_message, error);
				return false;
			}
			next_state.seed47 = seed47.toObject();
		}

		*output = std::move(next_state);
		return true;
	}

	bool ApplyLegacySampleCrsMigration(
		const QString& classification_crs,
		ValidationTaskState* state,
		QString* error_message) {
		if (state == nullptr) {
			SetTaskParseError(
				error_message,
				QStringLiteral("Project state output is null."));
			return false;
		}
		if (!state->legacy_sample_crs_assumed) {
			return true;
		}
		const QString normalized_crs = classification_crs.trimmed();
		if (normalized_crs.isEmpty()) {
			SetTaskParseError(
				error_message,
				QStringLiteral(
					"Legacy sample CRS migration requires a valid "
					"classification raster CRS."));
			return false;
		}
		state->classification_crs_wkt = normalized_crs;
		if (!state->sample_path.isEmpty() ||
			!state->samples.isEmpty()) {
			state->sample_source_crs_wkt = normalized_crs;
			state->sample_coordinate_crs_wkt = normalized_crs;
		}
		return true;
	}

}  // namespace remote_sampling_validator_internal
