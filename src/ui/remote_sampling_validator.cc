#include "stdafx.h"

#include "src/ui/remote_sampling_validator.h"
#include "src/core/accuracy_calculator.h"
#include "src/core/batch_sampler.h"
#include "src/core/project_file.h"
#include "src/core/quality_evaluator.h"
#include "src/core/raster_reader.h"
#include "src/core/report_exporter.h"
#include "src/core/sample_io.h"
#include "src/core/sampling_factory.h"
#include "src/core/vector_reader.h"
#include "src/core/core_types.h"
#include "src/core/environment_checker.h"
#include "ui_remote_sampling_validator.h"
#include "src/ui/map_canvas.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtGui/QCloseEvent>
#include <QtGui/QKeySequence>
#include <QtWidgets/QAction>
#include <QtWidgets/QDockWidget>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QToolBar>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>
#include <QtWidgets/QScrollArea>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStringList>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLineEdit>
#include <QtGui/QIntValidator>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>
#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QMetaObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QThread>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtCore/QList>

namespace {

	enum BatchTaskColumn {
		kBatchTaskIdColumn = 0,
		kBatchTaskTypeColumn,
		kBatchTaskInputColumn,
		kBatchTaskOutputColumn,
		kBatchTaskStatusColumn,
		kBatchTaskProgressColumn,
		kBatchTaskSampleCountColumn,
		kBatchTaskCompletionTimeColumn,
		kBatchTaskErrorColumn,
		kBatchTaskColumnCount,
	};

	constexpr int kBatchTaskStatusRole = Qt::UserRole;
	constexpr int kBatchTaskProgressRole = Qt::UserRole + 1;

	struct BatchWorkerTask {
		int task_id = 0;
		QString input_path;
		QString planned_output_path;
		QString output_directory;
	};

	QString FormatNumber(double value) {
		return QString::number(
			value,
			'g',
			15);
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

	constexpr int kQualityLocationOrdinary = 0;
	constexpr int kQualityLocationPure = 1;
	constexpr int kQualityLocationBoundaryOrMixed = 2;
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

	class SortableNumericTableWidgetItem :
		public QTableWidgetItem {
	public:
		SortableNumericTableWidgetItem(
			const QString& text,
			double sort_value,
			bool has_sort_value = true)
			: QTableWidgetItem(text) {
			setData(
				Qt::UserRole,
				sort_value);

			setData(
				Qt::UserRole + 1,
				has_sort_value);
		}

		bool operator<(
			const QTableWidgetItem& other) const override {
			const bool left_has_value =
				data(Qt::UserRole + 1).toBool();

			const bool right_has_value =
				other.data(
					Qt::UserRole + 1).toBool();

			if (left_has_value != right_has_value) {
				// 升序时有值排在“—”前面。
				return left_has_value;
			}

			if (!left_has_value) {
				return text() < other.text();
			}

			return data(Qt::UserRole).toDouble() <
				other.data(Qt::UserRole).toDouble();
		}
	};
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
	constexpr int kCurrentTaskFileVersion = 4;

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

	struct AccuracySampleSelection {
		QVector<sampling::Sample> eligible_samples;
		int pending_count = 0;
		int invalid_ground_truth_count = 0;
		int quality_e_count = 0;
		int invalid_classified_label_count = 0;
	};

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
		*output = std::move(next_state);
		return true;
	}

}  // namespace

RemoteSamplingValidator::RemoteSamplingValidator(QWidget* parent)
	: QMainWindow(parent),
	ui_(new Ui::RemoteSamplingValidatorClass()) {
	ui_->setupUi(this);

	qRegisterMetaType<sampling::RasterDisplayData>(
		"sampling::RasterDisplayData");

	qRegisterMetaType<sampling::StudyAreaDisplayData>(
		"sampling::StudyAreaDisplayData");

	connect(
		this,
		&RemoteSamplingValidator::
		StudyAreaLoadRequested,
		this,
		&RemoteSamplingValidator::
		HandleStudyAreaLoadRequested);

	setMinimumSize(1100, 700);
	resize(1440, 900);

	CreateActions();
	CreateCentralArea();
	CreateDockWidgets();
	CreateMenus();
	CreateToolBar();
	InitializeStatusBar();
	CheckCoreEnvironment();
	UpdateWindowTitle();
}

RemoteSamplingValidator::~RemoteSamplingValidator() {
	// 为非 closeEvent 路径保留兜底等待，防止工作线程访问已销毁的窗口。
	if (batch_thread_ != nullptr &&
		batch_thread_->isRunning()) {
		batch_thread_->requestInterruption();
		batch_thread_->quit();
		batch_thread_->wait();
	}

	delete ui_;
}

void RemoteSamplingValidator::closeEvent(
	QCloseEvent* event) {
	if (event == nullptr) {
		return;
	}

	if (!MaybeResolveUnsavedReview()) {
		event->ignore();
		return;
	}

	if (!MaybeContinueWithUnsavedChanges()) {
		event->ignore();
		return;
	}
	// B 的单任务接口当前不支持中途取消。requestInterruption()
	// 只阻止下一条任务启动，wait() 保证窗口销毁前线程已经结束。
	if (batch_thread_ != nullptr &&
		batch_thread_->isRunning()) {
		statusBar()->showMessage(
			tr("正在等待当前批处理任务安全结束……"));

		batch_thread_->requestInterruption();
		batch_thread_->quit();
		batch_thread_->wait();
	}

	event->accept();
}

void RemoteSamplingValidator::AppendLog(
	const QString& message) {
	if (log_text_edit_ == nullptr) {
		return;
	}

	const QString task_name =
		task_state_.task_name.trimmed().isEmpty()
		? tr("未命名任务")
		: task_state_.task_name;

	log_text_edit_->appendPlainText(
		tr("[%1] %2")
		.arg(
			task_name,
			message));
}

void RemoteSamplingValidator::MarkDirty() {
	if (is_restoring_state_) {
		return;
	}

	SetDirty(true);
}

void RemoteSamplingValidator::SetDirty(
	bool dirty) {
	is_dirty_ = dirty;
	UpdateWindowTitle();
}

void RemoteSamplingValidator::
UpdateWindowTitle() {
	const QString task_name =
		task_state_.task_name
		.trimmed()
		.isEmpty()
		? tr("未命名任务")
		: task_state_.task_name;

	const QString dirty_mark =
		is_dirty_
		? QStringLiteral("*")
		: QString();

	setWindowTitle(
		tr("%1%2 - 自动化遥感抽样验证软件")
		.arg(
			task_name,
			dirty_mark));
}

bool RemoteSamplingValidator::
MaybeContinueWithUnsavedChanges() {
	if (!is_dirty_) {
		return true;
	}

	const QMessageBox::StandardButton choice =
		QMessageBox::warning(
			this,
			tr("任务尚未保存"),
			tr("当前任务包含尚未保存的修改。\n"
				"是否先保存这些修改？"),
			QMessageBox::Save |
			QMessageBox::Discard |
			QMessageBox::Cancel,
			QMessageBox::Save);

	if (choice == QMessageBox::Save) {
		return SaveTask();
	}

	if (choice == QMessageBox::Discard) {
		return true;
	}

	return false;
}

bool RemoteSamplingValidator::
SaveTaskToFile(
	const QString& file_path) {
	if (file_path.trimmed().isEmpty()) {
		return false;
	}

	QString normalized_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	if (!normalized_path.endsWith(
		QStringLiteral(".json"),
		Qt::CaseInsensitive)) {
		normalized_path +=
			QStringLiteral(".json");
	}

	const sampling::OperationResult save_result =
		sampling::ProjectFile::SaveJsonObject(
			TaskStateToJson(task_state_),
			normalized_path);

	if (!save_result.ok) {
		QMessageBox::critical(
			this,
			tr("保存工程失败"),
			tr("无法保存工程文件：\n%1\n\n原因：%2")
			.arg(
				QDir::toNativeSeparators(
					normalized_path),
				save_result.message));
		return false;
	}

	current_project_path_ =
		normalized_path;

	SetDirty(false);

	AppendLog(
		tr("[任务] 工程保存成功：%1")
		.arg(
			QDir::toNativeSeparators(
				normalized_path)));

	statusBar()->showMessage(
		tr("工程保存成功"),
		5000);

	return true;
}

bool RemoteSamplingValidator::SaveTask() {
	QString target_path =
		current_project_path_;

	if (target_path.isEmpty()) {
		target_path =
			QFileDialog::getSaveFileName(
				this,
				tr("保存验证任务"),
				task_state_.task_name +
				QStringLiteral(".json"),
				tr("验证任务工程 (*.json)"));

		// 用户取消：不改变路径、状态和脏标记。
		if (target_path.isEmpty()) {
			return false;
		}
	}

	return SaveTaskToFile(
		target_path);
}

void RemoteSamplingValidator::
HandleSaveTask() {
	if (!MaybeResolveUnsavedReview()) {
		return;
	}

	SaveTask();
}

void RemoteSamplingValidator::
HandleNewTask() {
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("请等待批处理队列结束后再新建任务。"));

		return;
	}

	bool accepted = false;

	const QString task_name =
		QInputDialog::getText(
			this,
			tr("新建验证任务"),
			tr("任务名称："),
			QLineEdit::Normal,
			tr("未命名任务"),
			&accepted)
		.trimmed();

	// 用户取消或没有提供有效名称时不改变当前任务。
	if (!accepted) {
		return;
	}

	if (task_name.isEmpty()) {
		QMessageBox::warning(
			this,
			tr("无法新建任务"),
			tr("任务名称不能为空。"));
		return;
	}
	if (!MaybeResolveUnsavedReview()) {
		return;
	}
	if (!MaybeContinueWithUnsavedChanges()) {
		return;
	}

	ResetTaskUi();

	ValidationTaskState next_state;
	next_state.task_name =
		task_name;

	task_state_ =
		std::move(next_state);

	// ResetTaskUi() 执行时 task_state_ 还是旧任务，
	// 新状态提交后必须再刷新一次按钮和报告页。
	RefreshAccuracyEvaluationPage();

	current_project_path_.clear();

	SetDirty(true);

	AppendLog(
		tr("[任务] 已新建验证任务：%1")
		.arg(task_state_.task_name));

	statusBar()->showMessage(
		tr("已新建任务：%1")
		.arg(task_state_.task_name),
		5000);
}

void RemoteSamplingValidator::
HandleOpenTask() {
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("请等待批处理队列结束后再打开其他任务。"));

		return;
	}

	QString initial_directory;

	if (!current_project_path_.isEmpty()) {
		initial_directory =
			QFileInfo(current_project_path_)
			.absolutePath();
	}

	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("打开验证任务"),
			initial_directory,
			tr("验证任务工程 (*.json);;"
				"所有文件 (*.*)"));

	// 取消文件对话框时不改变当前任务。
	if (file_path.isEmpty()) {
		return;
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	ValidationTaskState next_state;
	QString error_message;

	// 先读入临时状态。
	if (!ReadTaskFile(
		absolute_path,
		&next_state,
		&error_message)) {
		QMessageBox::critical(
			this,
			tr("打开工程失败"),
			error_message);
		return;
	}

	// 在替换当前任务前验证所有引用文件。
	if (!ValidateTaskReferences(
		next_state,
		&error_message)) {
		QMessageBox::critical(
			this,
			tr("打开工程失败"),
			error_message);
		return;
	}
	// 文件和引用都有效后，再处理当前任务未保存修改。
	if (!MaybeResolveUnsavedReview()) {
		return;
	}
	if (!MaybeContinueWithUnsavedChanges()) {
		return;
	}

	const ValidationTaskState previous_state =
		task_state_;

	const QString previous_project_path =
		current_project_path_;

	const bool previous_dirty =
		is_dirty_;

	if (!RestoreTaskState(
		next_state,
		&error_message)) {
		const QString open_error =
			error_message;

		QString rollback_error;

		const bool rollback_ok =
			RestoreTaskState(
				previous_state,
				&rollback_error);

		current_project_path_ =
			previous_project_path;

		SetDirty(previous_dirty);

		QString message =
			tr("新工程恢复失败，未切换任务。\n\n"
				"新工程失败原因：%1")
			.arg(open_error);

		if (!rollback_ok) {
			message +=
				tr("\n\n严重错误：旧任务界面回滚失败：%1")
				.arg(rollback_error);
		}
		else {
			message +=
				tr("\n\n旧任务已经恢复。");
		}

		QMessageBox::critical(
			this,
			tr("打开工程失败"),
			message);

		AppendLog(
			tr("[任务][错误] 打开工程失败；"
				"原因：%1；旧任务回滚：%2")
			.arg(open_error)
			.arg(
				rollback_ok
				? tr("成功")
				: rollback_error));

		return;
	}

	current_project_path_ =
		absolute_path;

	SetDirty(false);

	AppendLog(
		tr("[任务] 工程打开成功：%1")
		.arg(
			QDir::toNativeSeparators(
				absolute_path)));

	statusBar()->showMessage(
		tr("工程打开成功"),
		5000);
}

bool RemoteSamplingValidator::
ReadTaskFile(
	const QString& file_path,
	ValidationTaskState* state,
	QString* error_message) const {
	if (state == nullptr) {
		SetTaskParseError(
			error_message,
			tr("工程状态输出为空。"));
		return false;
	}

	QJsonObject root;
	const sampling::OperationResult load_result =
		sampling::ProjectFile::LoadJsonObject(
			file_path,
			&root);

	if (!load_result.ok) {
		SetTaskParseError(
			error_message,
			load_result.message);
		return false;
	}

	return TaskStateFromJson(
		root,
		state,
		error_message);
}

bool RemoteSamplingValidator::
ValidateTaskReferences(
	const ValidationTaskState& state,
	QString* error_message) const {
	if (task_tab_widget_ == nullptr ||
		state.current_page_index < 0 ||
		state.current_page_index >=
		task_tab_widget_->count()) {
		SetTaskParseError(
			error_message,
			tr("工程中的当前页面编号超出范围。"));
		return false;
	}

	if (!state.study_area_path.isEmpty() &&
		state.classification_map_path
		.isEmpty()) {
		SetTaskParseError(
			error_message,
			tr("工程包含研究区，但没有分类图。"));
		return false;
	}

	if ((!state.sample_path.isEmpty() ||
		!state.samples.isEmpty()) &&
		state.classification_map_path
		.isEmpty()) {
		SetTaskParseError(
			error_message,
			tr("工程包含样本点，但没有分类图，"
				"无法确定样本点的目标坐标系。"));
		return false;
	}

	QStringList missing_files;

	const auto check_file =
		[&missing_files](
			const QString& label,
			const QString& path) {
				if (path.isEmpty()) {
					return;
				}

				if (!QFileInfo::exists(path)) {
					missing_files.append(
						QStringLiteral("%1：%2")
						.arg(
							label,
							QDir::
							toNativeSeparators(
								path)));
				}
		};

	check_file(
		tr("分类图"),
		state.classification_map_path);
	check_file(
		tr("研究区"),
		state.study_area_path);
	if (state.samples.isEmpty()) {
		check_file(
			tr("样本"),
			state.sample_path);
	}
	// 报告内容已嵌入工程文件；report_path 只是上次导出位置，
	// 即使 CSV 被移动或删除，也不应阻止工程恢复。
	check_file(
		tr("外部分层图层"),
		state.sampling_design
		.stratification_layer_path);

	check_file(
		tr("群单元图层"),
		state.sampling_design
		.cluster_layer_path);

	if (!missing_files.isEmpty()) {
		SetTaskParseError(
			error_message,
			tr("工程引用的下列文件不存在：\n\n%1")
			.arg(
				missing_files.join(
					QStringLiteral("\n"))));
		return false;
	}

	// 在替换旧任务前验证 B 能否打开分类图。
	std::unique_ptr<sampling::RasterReader>
		test_raster_reader;

	if (!state
		.classification_map_path
		.isEmpty()) {
		test_raster_reader =
			std::make_unique<
			sampling::RasterReader>();

		const sampling::OperationResult
			raster_result =
			test_raster_reader->Open(
				state
				.classification_map_path);

		if (!raster_result.ok) {
			SetTaskParseError(
				error_message,
				tr("分类图恢复验证失败：%1")
				.arg(
					raster_result
					.message));
			return false;
		}
	}
	//临时test_samples
	if (!state.study_area_path.isEmpty()) {
		auto test_vector_reader =
			std::make_unique<
			sampling::VectorReader>();

		const sampling::OperationResult
			vector_result =
			test_vector_reader->OpenRoi(
				state.study_area_path,
				test_raster_reader->
				info()
				.projection_wkt);

		if (!vector_result.ok) {
			SetTaskParseError(
				error_message,
				tr("研究区恢复验证失败：%1")
				.arg(
					vector_result
					.message));
			return false;
		}
	}

	if (state.samples.isEmpty() &&
		!state.sample_path.isEmpty()) {
		sampling::VectorReader
			test_sample_reader;

		QVector<sampling::Sample>
			test_samples;

		const sampling::OperationResult
			sample_result =
			test_sample_reader.ReadSamples(
				state.sample_path,
				&test_samples,
				test_raster_reader->
				info()
				.projection_wkt);

		if (!sample_result.ok) {
			SetTaskParseError(
				error_message,
				tr("样本点恢复验证失败：%1")
				.arg(sample_result.message));
			return false;
		}
	}

	return true;
}

bool RemoteSamplingValidator::
RestoreTaskState(
	const ValidationTaskState& state,
	QString* error_message) {
	if (error_message != nullptr) {
		error_message->clear();
	}

	is_restoring_state_ = true;

	ResetTaskUi();

	task_state_ = state;

	RestoreSamplingDesignControls(
		task_state_.sampling_design);

	if (!task_state_
		.classification_map_path
		.isEmpty() &&
		!LoadClassificationMap(
			task_state_
			.classification_map_path)) {
		is_restoring_state_ = false;

		SetTaskParseError(
			error_message,
			tr("分类图恢复失败。"));
		return false;
	}

	if (!task_state_.study_area_path
		.isEmpty() &&
		!LoadStudyArea(
			task_state_.study_area_path)) {
		is_restoring_state_ = false;

		SetTaskParseError(
			error_message,
			tr("研究区恢复失败。"));
		return false;
	}

	// 第 2 版工程的 samples 是确认结果的权威状态。
	// 第 1 版工程没有嵌入 samples，才读取外部样本文件。
	if (!task_state_.samples.isEmpty()) {
		selected_sample_index_ = 0;
		review_form_dirty_ = false;
		RefreshSampleViews();
	}
	else if (!task_state_.sample_path.isEmpty() &&
		!LoadSamplePoints(
			task_state_.sample_path)) {
		is_restoring_state_ = false;

		SetTaskParseError(
			error_message,
			tr("样本点恢复失败。"));

		return false;
	}

	RestoreLayerVisibility();
	RefreshAccuracyEvaluationPage();

	if (task_tab_widget_ != nullptr) {
		task_tab_widget_->setCurrentIndex(
			task_state_.current_page_index);
	}

	is_restoring_state_ = false;
	return true;
}

void RemoteSamplingValidator::
ResetTaskUi() {
	raster_reader_.reset();
	vector_reader_.reset();

	if (map_canvas_ != nullptr) {
		map_canvas_->ClearAllLayers();
	}

	if (layer_tree_widget_ != nullptr) {
		QSignalBlocker blocker(
			layer_tree_widget_);

		layer_tree_widget_->clear();
	}

	// clear() 已经删除节点，必须立即清空悬空指针。
	classification_layer_item_ = nullptr;
	study_area_layer_item_ = nullptr;
	sample_points_layer_item_ = nullptr;

	const auto reset_metadata_tree =
		[this](
			QTreeWidget* tree,
			const QString& message) {
				if (tree == nullptr) {
					return;
				}

				tree->clear();

				auto* item =
					new QTreeWidgetItem(tree);

				item->setText(
					0,
					tr("状态"));

				item->setText(
					1,
					message);
		};

	reset_metadata_tree(
		classification_metadata_tree_widget_,
		tr("尚未加载分类图"));

	reset_metadata_tree(
		study_area_metadata_tree_widget_,
		tr("尚未加载研究区"));

	reset_metadata_tree(
		sample_metadata_tree_widget_,
		tr("尚未导入样本点"));

	if (fit_classification_action_ !=
		nullptr) {
		fit_classification_action_->
			setEnabled(false);
	}

	if (fit_study_area_action_ !=
		nullptr) {
		fit_study_area_action_->
			setEnabled(false);
	}

	if (export_sample_points_action_ !=
		nullptr) {
		export_sample_points_action_->
			setEnabled(false);
	}

	if (task_tab_widget_ != nullptr) {
		QSignalBlocker blocker(
			task_tab_widget_);

		task_tab_widget_->
			setCurrentIndex(0);
	}
	selected_sample_index_ = -1;
	review_form_dirty_ = false;

	if (sample_table_widget_ != nullptr) {
		QSignalBlocker blocker(
			sample_table_widget_);

		sample_table_widget_->clearContents();
		sample_table_widget_->setRowCount(0);
		sample_table_widget_->clearSelection();
	}
	if (review_history_table_widget_ !=
		nullptr) {
		QSignalBlocker blocker(
			review_history_table_widget_);

		review_history_table_widget_->
			clearContents();

		review_history_table_widget_->
			setRowCount(0);
	}
	if (batch_task_table_widget_ != nullptr) {
		QSignalBlocker blocker(
			batch_task_table_widget_);

		batch_task_table_widget_->clearContents();
		batch_task_table_widget_->setRowCount(0);
		batch_task_table_widget_->clearSelection();
	}

	is_batch_running_ = false;
	next_batch_task_id_ = 1;
	UpdateBatchButtons();

	if (sample_statistics_label_ != nullptr) {
		sample_statistics_label_->setText(
			tr("样本总数：0　已确认：0　精度有效：0　待确认：0"));
	}

	ClearAccuracyReport(
		tr("暂无有效精度报告。"
			"请先完成样本确认并生成报告。"));

	ClearSelectedSample();
	RestoreSamplingDesignControls(
		SamplingDesignState());

}

void RemoteSamplingValidator::
ClearSamplesAndReport(
	const QString& reason) {
	task_state_.sample_path.clear();
	task_state_.samples.clear();
	task_state_.review_records.clear();
	task_state_.sample_layer_visible = true;

	selected_sample_index_ = -1;
	review_form_dirty_ = false;

	if (map_canvas_ != nullptr) {
		map_canvas_->ClearLayer(
			MapLayerType::kSamplePoints);
	}

	if (layer_tree_widget_ != nullptr &&
		sample_points_layer_item_ != nullptr) {
		QSignalBlocker blocker(
			layer_tree_widget_);

		const int item_index =
			layer_tree_widget_->
			indexOfTopLevelItem(
				sample_points_layer_item_);

		if (item_index >= 0) {
			delete layer_tree_widget_->
				takeTopLevelItem(item_index);
		}

		sample_points_layer_item_ = nullptr;
	}

	if (sample_metadata_tree_widget_ != nullptr) {
		sample_metadata_tree_widget_->clear();

		auto* status_item =
			new QTreeWidgetItem(
				sample_metadata_tree_widget_);

		status_item->setText(
			0,
			tr("状态"));

		status_item->setText(
			1,
			tr("尚未导入或生成样本点"));
	}

	if (export_sample_points_action_ != nullptr) {
		export_sample_points_action_->
			setEnabled(false);
	}

	RefreshSampleTable();
	RefreshSampleStatistics();
	RefreshReviewHistoryTable();
	ClearSelectedSample();
	ClearAccuracyReport(reason);
}

void RemoteSamplingValidator::
ClearStudyAreaAndDependentState(
	const QString& reason) {
	vector_reader_.reset();

	task_state_.study_area_path.clear();
	task_state_.study_area_layer_visible = true;

	if (map_canvas_ != nullptr) {
		map_canvas_->ClearLayer(
			MapLayerType::kStudyArea);
	}

	if (layer_tree_widget_ != nullptr &&
		study_area_layer_item_ != nullptr) {
		QSignalBlocker blocker(
			layer_tree_widget_);

		const int item_index =
			layer_tree_widget_->
			indexOfTopLevelItem(
				study_area_layer_item_);

		if (item_index >= 0) {
			delete layer_tree_widget_->
				takeTopLevelItem(item_index);
		}

		study_area_layer_item_ = nullptr;
	}

	if (study_area_metadata_tree_widget_ != nullptr) {
		study_area_metadata_tree_widget_->clear();

		auto* status_item =
			new QTreeWidgetItem(
				study_area_metadata_tree_widget_);

		status_item->setText(
			0,
			tr("状态"));

		status_item->setText(
			1,
			tr("尚未加载研究区"));
	}

	if (fit_study_area_action_ != nullptr) {
		fit_study_area_action_->setEnabled(false);
	}

	ClearSamplesAndReport(reason);
	InvalidateStratumPlan();
	InvalidateClusterInfo();
	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
RestoreLayerVisibility() {
	if (layer_tree_widget_ == nullptr ||
		map_canvas_ == nullptr) {
		return;
	}

	QSignalBlocker blocker(
		layer_tree_widget_);

	if (classification_layer_item_ !=
		nullptr) {
		classification_layer_item_->
			setCheckState(
				0,
				task_state_
				.classification_layer_visible
				? Qt::Checked
				: Qt::Unchecked);

		map_canvas_->SetLayerVisible(
			MapLayerType::kClassificationMap,
			task_state_
			.classification_layer_visible);
	}

	if (study_area_layer_item_ !=
		nullptr) {
		study_area_layer_item_->
			setCheckState(
				0,
				task_state_
				.study_area_layer_visible
				? Qt::Checked
				: Qt::Unchecked);

		map_canvas_->SetLayerVisible(
			MapLayerType::kStudyArea,
			task_state_
			.study_area_layer_visible);
	}

	if (sample_points_layer_item_ !=
		nullptr) {
		sample_points_layer_item_->
			setCheckState(
				0,
				task_state_
				.sample_layer_visible
				? Qt::Checked
				: Qt::Unchecked);

		map_canvas_->SetLayerVisible(
			MapLayerType::kSamplePoints,
			task_state_
			.sample_layer_visible);
	}
}

void RemoteSamplingValidator::ShowClassificationMapError(
	const QString& file_path,
	const QString& reason) {
	const QString display_path =
		QDir::toNativeSeparators(file_path);

	const QString display_reason =
		reason.trimmed().isEmpty()
		? tr("未知错误。")
		: reason;

	const QString error_message =
		tr("无法加载所选分类图：\n%1\n\n原因：%2")
		.arg(display_path)
		.arg(display_reason);

	QMessageBox::critical(
		this,
		tr("分类图加载失败"),
		error_message);

	AppendLog(
		tr("[数据][错误] 分类图加载失败：%1；原因：%2")
		.arg(display_path)
		.arg(display_reason));

	statusBar()->showMessage(
		tr("分类图加载失败"),
		5000);
}

bool RemoteSamplingValidator::TrySetRasterDisplayData(
	const sampling::RasterDisplayData& data,
	const QString& source_path) {
	if (map_canvas_ == nullptr) {
		ShowClassificationMapError(
			source_path,
			tr("地图画布尚未初始化。"));
		return false;
	}

	QString display_error;

	if (!map_canvas_->SetRasterLayer(
		data,
		&display_error)) {
		ShowClassificationMapError(
			source_path,
			display_error);
		return false;
	}

	if (fit_classification_action_ != nullptr) {
		fit_classification_action_->setEnabled(true);
	}

	AppendLog(
		tr("[地图] 分类图显示数据更新成功：%1")
		.arg(QDir::toNativeSeparators(
			source_path)));

	return true;
}

bool RemoteSamplingValidator::TrySetStudyAreaDisplayData(
	const sampling::StudyAreaDisplayData& data,
	const QString& source_path) {
	if (map_canvas_ == nullptr) {
		ShowStudyAreaError(
			source_path,
			tr("地图画布尚未初始化。"));
		return false;
	}

	QString display_error;

	if (!map_canvas_->SetStudyAreaLayer(
		data,
		&display_error)) {
		ShowStudyAreaError(
			source_path,
			display_error);
		return false;
	}

	if (fit_study_area_action_ != nullptr) {
		fit_study_area_action_->setEnabled(true);
	}

	AppendLog(
		tr("[地图] 研究区显示数据更新成功：%1")
		.arg(QDir::toNativeSeparators(
			source_path)));

	return true;
}

bool RemoteSamplingValidator::ApplyRasterDisplayData(
	const QString& file_path,
	const sampling::RasterDisplayData& data) {
	return TrySetRasterDisplayData(
		data,
		file_path);
}

bool RemoteSamplingValidator::ApplyStudyAreaDisplayData(
	const QString& file_path,
	const sampling::StudyAreaDisplayData& data) {
	return TrySetStudyAreaDisplayData(
		data,
		file_path);
}

void RemoteSamplingValidator::ShowStudyAreaError(
	const QString& file_path,
	const QString& reason) {
	const QString display_path =
		file_path.trimmed().isEmpty()
		? tr("未提供路径")
		: QDir::toNativeSeparators(file_path);

	const QString display_reason =
		reason.trimmed().isEmpty()
		? tr("未知错误。")
		: reason;

	const QString error_message =
		tr("无法加载所选研究区：\n%1\n\n原因：%2")
		.arg(display_path)
		.arg(display_reason);

	QMessageBox::critical(
		this,
		tr("研究区加载失败"),
		error_message);

	AppendLog(
		tr("[研究区][错误] 加载失败：%1；原因：%2")
		.arg(display_path)
		.arg(display_reason));

	statusBar()->showMessage(
		tr("研究区加载失败"),
		5000);
}

void RemoteSamplingValidator::
ShowSamplePointsError(
	const QString& file_path,
	const QString& reason) {
	const QString display_path =
		file_path.trimmed().isEmpty()
		? tr("未提供路径")
		: QDir::toNativeSeparators(
			file_path);

	const QString display_reason =
		reason.trimmed().isEmpty()
		? tr("未知错误。")
		: reason;

	QMessageBox::critical(
		this,
		tr("样本点导入失败"),
		tr("无法导入样本点：\n%1\n\n原因：%2")
		.arg(
			display_path,
			display_reason));

	AppendLog(
		tr("[样本][错误] 导入失败：%1；原因：%2")
		.arg(
			display_path,
			display_reason));

	statusBar()->showMessage(
		tr("样本点导入失败"),
		5000);
}

void RemoteSamplingValidator::ApplyStudyAreaLoadResult(
	const QString& file_path,
	bool ok,
	const QString& error_message,
	const QString& geometry_type,
	qint64 feature_count,
	const QString& coordinate_system,
	const QString& extent) {
	if (!ok) {
		ShowStudyAreaError(
			file_path,
			error_message);
		return;
	}

	if (file_path.trimmed().isEmpty()) {
		ShowStudyAreaError(
			file_path,
			tr("研究区读取接口没有返回文件路径。"));
		return;
	}

	if (feature_count <= 0) {
		ShowStudyAreaError(
			file_path,
			tr("研究区中没有有效要素。"));
		return;
	}

	if (study_area_metadata_tree_widget_ == nullptr ||
		layer_tree_widget_ == nullptr) {
		ShowStudyAreaError(
			file_path,
			tr("研究区界面尚未初始化。"));
		return;
	}

	const QString absolute_path =
		QFileInfo(file_path).absoluteFilePath();

	const QString display_path =
		QDir::toNativeSeparators(absolute_path);

	const QString display_geometry_type =
		geometry_type.trimmed().isEmpty()
		? tr("未知")
		: geometry_type;

	const QString display_coordinate_system =
		coordinate_system.trimmed().isEmpty()
		? tr("未定义")
		: coordinate_system;

	const QString display_extent =
		extent.trimmed().isEmpty()
		? tr("未定义")
		: extent;

	// 所有检查都通过以后，才开始更新正式界面状态。
	task_state_.study_area_path =
		absolute_path;

	study_area_metadata_tree_widget_->clear();

	const auto add_metadata_row =
		[this](const QString& property,
			const QString& value) {
				auto* item = new QTreeWidgetItem(
					study_area_metadata_tree_widget_);
				item->setText(0, property);
				item->setText(1, value);
				item->setToolTip(1, value);
		};

	add_metadata_row(
		tr("路径"),
		display_path);

	add_metadata_row(
		tr("几何类型"),
		display_geometry_type);

	add_metadata_row(
		tr("要素数量"),
		QString::number(feature_count));

	add_metadata_row(
		tr("坐标系"),
		display_coordinate_system);

	add_metadata_row(
		tr("空间范围"),
		display_extent);

	// 节点只创建一次；后续加载只更新内容。
	{
		QSignalBlocker blocker(
			layer_tree_widget_);

		if (study_area_layer_item_ == nullptr) {
			study_area_layer_item_ =
				new QTreeWidgetItem();

			study_area_layer_item_->setFlags(
				study_area_layer_item_->flags() |
				Qt::ItemIsUserCheckable |
				Qt::ItemIsSelectable |
				Qt::ItemIsEnabled);

			study_area_layer_item_->setCheckState(
				0,
				Qt::Checked);

			// 如果分类图尚未加载，先位于 0；
			// 分类图以后插入 0 时会自动把研究区推到 1。
			const int insertion_index =
				classification_layer_item_ == nullptr
				? 0
				: 1;

			layer_tree_widget_->insertTopLevelItem(
				insertion_index,
				study_area_layer_item_);
		}

		const QString file_name =
			QFileInfo(absolute_path).fileName();

		study_area_layer_item_->setText(
			0,
			tr("研究区：%1").arg(file_name));

		study_area_layer_item_->setToolTip(
			0,
			display_path);

		study_area_layer_item_->setData(
			0,
			Qt::UserRole,
			QStringLiteral("study_area"));

		study_area_layer_item_->setData(
			0,
			Qt::UserRole + 1,
			absolute_path);

		study_area_layer_item_->setData(
			0,
			Qt::UserRole + 2,
			display_geometry_type);
	}

	// 必须放在 QSignalBlocker 作用域外，
	// 让 currentItemChanged 信号正常更新当前操作图层。
	layer_tree_widget_->setCurrentItem(
		study_area_layer_item_);

	if (data_import_page_index_ >= 0) {
		task_tab_widget_->setCurrentIndex(
			data_import_page_index_);
	}

	if (coordinate_system.trimmed().isEmpty()) {
		AppendLog(
			tr("[研究区][警告] 研究区没有坐标系：%1")
			.arg(display_path));
	}

	if (extent.trimmed().isEmpty()) {
		AppendLog(
			tr("[研究区][警告] 研究区空间范围未定义：%1")
			.arg(display_path));
	}

	AppendLog(
		tr("[研究区] 加载成功：%1；"
			"几何类型：%2；要素数量：%3")
		.arg(display_path)
		.arg(display_geometry_type)
		.arg(feature_count));

	statusBar()->showMessage(
		tr("研究区加载成功"),
		5000);

	// 研究区变化会影响分层统计，也可能影响可用群统计。
	InvalidateStratumPlan();
	InvalidateClusterInfo();
	RefreshSamplingDesign();

	MarkDirty();
}

void RemoteSamplingValidator::
HandleAddClassificationMap() {
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("批处理正在使用当前分类图，"
				"请等待队列结束后再替换分类图。"));

		return;
	}

	QString initial_directory;

	if (!task_state_.classification_map_path.isEmpty()) {
		initial_directory =
			QFileInfo(task_state_.classification_map_path)
			.absolutePath();
	}

	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择分类图"),
			initial_directory,
			tr("GeoTIFF 文件 (*.tif *.tiff);;"
				"其他 GDAL 支持的栅格文件 (*.*)"));

	// 用户取消时不改变现有状态。
	if (file_path.isEmpty()) {
		return;
	}

	LoadClassificationMap(file_path);
}

bool RemoteSamplingValidator::
LoadClassificationMap(
	const QString& file_path) {
	const QString absolute_path =
		QFileInfo(file_path).absoluteFilePath();

	auto candidate_reader =
		std::make_unique<
		sampling::RasterReader>();

	const sampling::OperationResult
		open_result =
		candidate_reader->Open(
			absolute_path);

	if (!open_result.ok) {
		ShowClassificationMapError(
			absolute_path,
			open_result.message);
		return false;
	}

	const sampling::RasterInfo&
		raster_info =
		candidate_reader->info();

	const sampling::RasterDisplayData&
		display_data =
		candidate_reader->
		display_data();

	if (!ApplyRasterDisplayData(
		absolute_path,
		display_data)) {
		return false;
	}

	// 打开工程恢复时，task_state_ 中已经装有新任务的完整状态，
	// 不能把工程内的研究区和样本清除。
	if (!is_restoring_state_) {
		ClearStudyAreaAndDependentState(
			tr("分类图已更换，旧研究区、样本和报告已清理。"));
	}

	// 地图显示成功后才更新正式状态。
	task_state_.classification_map_path =
		absolute_path;

	const QString display_path =
		QDir::toNativeSeparators(
			absolute_path);

	const QString
		display_coordinate_system =
		display_data
		.coordinate_system
		.trimmed()
		.isEmpty()
		? tr("未定义")
		: display_data
		.coordinate_system;

	classification_metadata_tree_widget_->
		clear();

	const auto add_metadata_row =
		[this](
			const QString& property,
			const QString& value) {
				auto* item =
					new QTreeWidgetItem(
						classification_metadata_tree_widget_);

				item->setText(
					0,
					property);

				item->setText(
					1,
					value);

				item->setToolTip(
					1,
					value);
		};

	add_metadata_row(
		tr("路径"),
		display_path);

	add_metadata_row(
		tr("宽"),
		QString::number(
			raster_info.width));

	add_metadata_row(
		tr("高"),
		QString::number(
			raster_info.height));

	add_metadata_row(
		tr("波段数"),
		QString::number(
			raster_info.band_count));

	add_metadata_row(
		tr("数据类型"),
		raster_info.data_type_name);

	add_metadata_row(
		tr("坐标系"),
		display_coordinate_system);

	add_metadata_row(
		tr("范围"),
		FormatExtent(
			display_data.extent));

	{
		QSignalBlocker blocker(
			layer_tree_widget_);

		if (classification_layer_item_ ==
			nullptr) {
			classification_layer_item_ =
				new QTreeWidgetItem();

			classification_layer_item_->
				setFlags(
					classification_layer_item_->
					flags() |
					Qt::ItemIsUserCheckable |
					Qt::ItemIsSelectable |
					Qt::ItemIsEnabled);

			classification_layer_item_->
				setCheckState(
					0,
					Qt::Checked);

			layer_tree_widget_->
				insertTopLevelItem(
					0,
					classification_layer_item_);
		}

		const QString file_name =
			QFileInfo(absolute_path)
			.fileName();

		classification_layer_item_->
			setText(
				0,
				tr("分类图：%1")
				.arg(file_name));

		classification_layer_item_->
			setToolTip(
				0,
				display_path);

		classification_layer_item_->
			setData(
				0,
				Qt::UserRole,
				QStringLiteral(
					"classification_map"));

		classification_layer_item_->
			setData(
				0,
				Qt::UserRole + 1,
				absolute_path);
	}

	layer_tree_widget_->setCurrentItem(
		classification_layer_item_);

	if (data_import_page_index_ >= 0) {
		task_tab_widget_->setCurrentIndex(
			data_import_page_index_);
	}

	// 最后提交底层 Reader。
	raster_reader_ =
		std::move(candidate_reader);

	AppendLog(
		tr("[数据] 分类图加载和显示成功：%1")
		.arg(display_path));

	statusBar()->showMessage(
		tr("分类图加载成功"),
		5000);

	// 分类图变化后，按类别分层的旧统计已经失效。
	InvalidateStratumPlan();
	RefreshSamplingDesign();

	MarkDirty();
	return true;
}

void RemoteSamplingValidator::
HandleAddStudyArea() {
	QString initial_directory;

	if (!task_state_.study_area_path.isEmpty()) {
		initial_directory =
			QFileInfo(task_state_.study_area_path)
			.absolutePath();
	}

	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择研究区"),
			initial_directory,
			tr("研究区文件 (*.shp *.geojson *.json);;"
				"ESRI Shapefile (*.shp);;"
				"GeoJSON (*.geojson *.json);;"
				"所有文件 (*.*)"));

	// 用户取消时不改变现有状态。
	if (file_path.isEmpty()) {
		return;
	}

	AppendLog(
		tr("[研究区] 开始读取：%1")
		.arg(
			QDir::toNativeSeparators(
				file_path)));

	emit StudyAreaLoadRequested(
		file_path);
}

void RemoteSamplingValidator::
HandleStudyAreaLoadRequested(
	const QString& file_path) {
	LoadStudyArea(file_path);
}

bool RemoteSamplingValidator::
LoadStudyArea(
	const QString& file_path) {
	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		ShowStudyAreaError(
			file_path,
			tr("请先成功加载分类图。"));
		return false;
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	auto candidate_reader =
		std::make_unique<
		sampling::VectorReader>();

	const sampling::OperationResult
		open_result =
		candidate_reader->OpenRoi(
			absolute_path,
			raster_reader_->
			info()
			.projection_wkt);

	if (!open_result.ok) {
		ShowStudyAreaError(
			absolute_path,
			open_result.message);
		return false;
	}

	const sampling::
		StudyAreaDisplayData&
		display_data =
		candidate_reader->
		display_data();

	if (!ApplyStudyAreaDisplayData(
		absolute_path,
		display_data)) {
		return false;
	}

	if (!is_restoring_state_) {
		ClearSamplesAndReport(
			tr("研究区已更换，旧样本、确认记录和报告已清理。"));
	}

	const sampling::RoiInfo&
		roi_info =
		candidate_reader->info();

	vector_reader_ =
		std::move(candidate_reader);

	ApplyStudyAreaLoadResult(
		absolute_path,
		true,
		QString(),
		tr("Polygon / MultiPolygon"),
		roi_info.feature_count,
		display_data.coordinate_system,
		FormatExtent(
			display_data.extent));

	return true;
}

void RemoteSamplingValidator::
HandleImportSamplePoints() {
	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		QMessageBox::warning(
			this,
			tr("无法导入样本点"),
			tr("请先加载分类图，以确定样本点的目标坐标系。"));
		return;
	}

	QString initial_directory;

	if (!task_state_.sample_path.isEmpty()) {
		initial_directory =
			QFileInfo(task_state_.sample_path)
			.absolutePath();
	}

	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("导入样本点"),
			initial_directory,
			tr("样本文件 "
				"(*.csv *.shp *.geojson *.json *.gpkg);;"
				"CSV (*.csv);;"
				"ESRI Shapefile (*.shp);;"
				"GeoJSON (*.geojson *.json);;"
				"GeoPackage (*.gpkg);;"
				"所有文件 (*.*)"));

	// 取消时不能改变旧样本。
	if (file_path.isEmpty()) {
		return;
	}

	if (!MaybeResolveUnsavedReview()) {
		return;
	}

	LoadSamplePoints(file_path);
}

void RemoteSamplingValidator::
HandleExportSamplePoints() {
	if (task_state_.samples.isEmpty()) {
		QMessageBox::warning(
			this,
			tr("无法导出样本"),
			tr("当前没有可导出的样本。"));
		return;
	}

	if (!MaybeResolveUnsavedReview()) {
		return;
	}

	QString initial_directory;

	if (!task_state_.sample_path.isEmpty()) {
		initial_directory =
			QFileInfo(task_state_.sample_path)
			.absolutePath();
	}
	else if (!current_project_path_.isEmpty()) {
		initial_directory =
			QFileInfo(current_project_path_)
			.absolutePath();
	}

	QString file_path =
		QFileDialog::getSaveFileName(
			this,
			tr("导出样本 CSV"),
			initial_directory,
			tr("CSV (*.csv)"));

	if (file_path.isEmpty()) {
		return;
	}

	if (!file_path.endsWith(
		QStringLiteral(".csv"),
		Qt::CaseInsensitive)) {
		file_path += QStringLiteral(".csv");
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	const sampling::OperationResult result =
		sampling::SampleIo::ExportCsv(
			task_state_.samples,
			absolute_path);

	if (!result.ok) {
		const QString display_path =
			QDir::toNativeSeparators(
				absolute_path);

		QMessageBox::critical(
			this,
			tr("样本导出失败"),
			tr("无法导出样本 CSV：\n%1\n\n原因：%2")
			.arg(
				display_path,
				result.message));

		AppendLog(
			tr("[样本][错误] 导出 CSV 失败；"
				"路径=%1；原因=%2")
			.arg(
				display_path,
				result.message));

		statusBar()->showMessage(
			tr("样本导出失败"),
			5000);
		return;
	}

	task_state_.sample_path =
		absolute_path;

	UpdateSampleLayerNode();
	MarkDirty();

	AppendLog(
		tr("[样本] CSV 导出成功：%1；样本总数：%2")
		.arg(
			QDir::toNativeSeparators(
				absolute_path))
		.arg(task_state_.samples.size()));

	statusBar()->showMessage(
		tr("样本 CSV 导出成功，共 %1 个")
		.arg(task_state_.samples.size()),
		5000);
}

bool RemoteSamplingValidator::
LoadSamplePoints(
	const QString& file_path) {
	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		ShowSamplePointsError(
			file_path,
			tr("请先成功加载分类图。"));
		return false;
	}

	if (map_canvas_ == nullptr ||
		layer_tree_widget_ == nullptr ||
		sample_metadata_tree_widget_ ==
		nullptr) {
		ShowSamplePointsError(
			file_path,
			tr("样本点界面尚未初始化。"));
		return false;
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	// 必须使用临时列表，失败时不能覆盖旧样本。
	QVector<sampling::Sample> next_samples;
	sampling::OperationResult read_result;

	if (QFileInfo(absolute_path)
		.suffix()
		.compare(
			QStringLiteral("csv"),
			Qt::CaseInsensitive) == 0) {
		read_result =
			sampling::SampleIo::ImportCsv(
				absolute_path,
				&next_samples);
	}
	else {
		const QString target_projection_wkt =
			raster_reader_->info()
			.projection_wkt;

		if (target_projection_wkt
			.trimmed()
			.isEmpty()) {
			ShowSamplePointsError(
				file_path,
				tr("分类图没有有效坐标系，"
					"无法确定样本点的目标坐标系。"));
			return false;
		}

		sampling::VectorReader sample_reader;

		read_result =
			sample_reader.ReadSamples(
				absolute_path,
				&next_samples,
				target_projection_wkt);
	}

	if (!read_result.ok) {
		ShowSamplePointsError(
			absolute_path,
			read_result.message);
		return false;
	}

	QString sample_validation_error;

	if (!ValidateImportedSamples(
		next_samples,
		&sample_validation_error)) {
		ShowSamplePointsError(
			absolute_path,
			tr("样本数据校验失败：%1")
			.arg(sample_validation_error));
		return false;
	}

	task_state_.sample_path =
		absolute_path;

	task_state_.samples =
		std::move(next_samples);

	// 新导入的样本不能继续使用上一批样本的确认历史。
	task_state_.review_records.clear();

	ClearAccuracyReport(
		tr("样本已重新导入，"
			"请重新生成精度报告。"));

	selected_sample_index_ =
		task_state_.samples.isEmpty()
		? -1
		: 0;

	review_form_dirty_ = false;

	RefreshSampleViews();

	if (sample_points_layer_item_ != nullptr) {
		layer_tree_widget_->setCurrentItem(
			sample_points_layer_item_);
	}

	if (sample_confirmation_page_index_ >= 0) {
		task_tab_widget_->setCurrentIndex(
			sample_confirmation_page_index_);
	}

	AppendLog(
		tr("[样本] 导入成功：%1；样本总数：%2")
		.arg(
			QDir::toNativeSeparators(
				absolute_path))
		.arg(task_state_.samples.size()));

	statusBar()->showMessage(
		tr("样本点导入成功，共 %1 个")
		.arg(task_state_.samples.size()),
		5000);

	MarkDirty();
	return true;
}

void RemoteSamplingValidator::
RefreshSampleTable() {
	if (sample_table_widget_ == nullptr) {
		return;
	}

	QSignalBlocker blocker(
		sample_table_widget_);

	sample_table_widget_->clearContents();
	sample_table_widget_->setRowCount(
		task_state_.samples.size());

	for (int sample_index = 0;
		sample_index < task_state_.samples.size();
		++sample_index) {
		const sampling::Sample& sample =
			task_state_.samples.at(
				sample_index);

		const auto set_item =
			[this, sample_index](
				int column,
				const QString& text) {
					auto* item =
						new QTableWidgetItem(text);

					item->setData(
						Qt::UserRole,
						sample_index);

					sample_table_widget_->setItem(
						sample_index,
						column,
						item);
			};

		set_item(
			0,
			QString::number(sample.sample_id));

		set_item(1, FormatNumber(sample.x));
		set_item(2, FormatNumber(sample.y));

		set_item(
			3,
			sampling::SamplingMethodToString(
				sample.sampling_method));
		set_item(
			4,
			sample.stratum_id.isEmpty()
			? tr("-")
			: sample.stratum_id);

		set_item(
			5,
			sample.cluster_id.isEmpty()
			? tr("-")
			: sample.cluster_id);

		set_item(
			6,
			sample.classified_label >= 0
			? QString::number(
				sample.classified_label)
			: tr("未取值"));

		set_item(
			7,
			sample.ground_truth_label >= 0
			? QString::number(
				sample.ground_truth_label)
			: tr("未填写"));

		set_item(
			8,
			sampling::ReviewStatusToString(
				sample.review_status));

		set_item(
			9,
			sampling::QualityLevelToString(
				sample.quality_level));
	}

	if (selected_sample_index_ >= 0 &&
		selected_sample_index_ <
		task_state_.samples.size()) {
		sample_table_widget_->selectRow(
			selected_sample_index_);
	}
	else {
		sample_table_widget_->clearSelection();
	}
}

void RemoteSamplingValidator::
RefreshSampleStatistics() {
	if (sample_statistics_label_ == nullptr) {
		return;
	}

	int confirmed_count = 0;
	int accuracy_eligible_count = 0;

	for (const sampling::Sample& sample :
		task_state_.samples) {
		if (sample.review_status !=
			sampling::ReviewStatus::kPending) {
			++confirmed_count;
		}

		if (IsSampleEligibleForAccuracy(sample)) {
			++accuracy_eligible_count;
		}
	}

	const int total_count =
		task_state_.samples.size();

	const int pending_count =
		total_count - confirmed_count;

	sample_statistics_label_->setText(
		tr("样本总数：%1　已确认：%2　"
			"精度有效：%3　待确认：%4")
		.arg(total_count)
		.arg(confirmed_count)
		.arg(accuracy_eligible_count)
		.arg(pending_count));
}

void RemoteSamplingValidator::
RefreshReviewHistoryTable() {
	if (review_history_table_widget_ ==
		nullptr) {
		return;
	}

	QSignalBlocker blocker(
		review_history_table_widget_);

	review_history_table_widget_->
		setSortingEnabled(false);

	review_history_table_widget_->
		clearContents();

	QVector<sampling::ReviewRecord> ordered_records =
		task_state_.review_records;

	std::stable_sort(
		ordered_records.begin(),
		ordered_records.end(),
		[](const sampling::ReviewRecord& left,
			const sampling::ReviewRecord& right) {
				return left.review_time <
					right.review_time;
		});

	review_history_table_widget_->
		setRowCount(
			ordered_records.size());

	for (int row = 0;
		row < ordered_records.size();
		++row) {
		const sampling::ReviewRecord& record =
			ordered_records.at(row);

		const auto set_item =
			[this, row](
				int column,
				const QString& text) {
					review_history_table_widget_->
						setItem(
							row,
							column,
							new QTableWidgetItem(
								text));
			};

		set_item(
			0,
			QString::number(
				record.sample_id));

		set_item(
			1,
			record.old_label >= 0
			? QString::number(
				record.old_label)
			: tr("-"));

		set_item(
			2,
			record.new_label >= 0
			? QString::number(
				record.new_label)
			: tr("-"));

		set_item(
			3,
			sampling::ReviewStatusToString(
				record.review_status));

		set_item(
			4,
			sampling::QualityLevelToString(
				record.quality_level));

		set_item(
			5,
			record.reviewer.isEmpty()
			? tr("-")
			: record.reviewer);

		set_item(
			6,
			FormatLocalDateTime(
				record.review_time,
				tr("-")));

		set_item(
			7,
			record.note.isEmpty()
			? tr("-")
			: record.note);
	}

	review_history_table_widget_->
		resizeRowsToContents();
}

void RemoteSamplingValidator::
UpdateSampleLayerNode() {
	if (sample_metadata_tree_widget_ == nullptr ||
		layer_tree_widget_ == nullptr) {
		return;
	}

	const int sample_count =
		task_state_.samples.size();

	const QString display_path =
		task_state_.sample_path.isEmpty()
		? tr("内存中的样本列表")
		: QDir::toNativeSeparators(
			task_state_.sample_path);

	sample_metadata_tree_widget_->clear();

	auto* path_item =
		new QTreeWidgetItem(
			sample_metadata_tree_widget_);

	path_item->setText(0, tr("路径"));
	path_item->setText(1, display_path);
	path_item->setToolTip(1, display_path);

	auto* total_item =
		new QTreeWidgetItem(
			sample_metadata_tree_widget_);

	total_item->setText(0, tr("样本总数"));
	total_item->setText(
		1,
		QString::number(sample_count));

	{
		QSignalBlocker blocker(
			layer_tree_widget_);

		if (sample_points_layer_item_ ==
			nullptr) {
			sample_points_layer_item_ =
				new QTreeWidgetItem();

			sample_points_layer_item_->setFlags(
				sample_points_layer_item_->flags() |
				Qt::ItemIsUserCheckable |
				Qt::ItemIsSelectable |
				Qt::ItemIsEnabled);

			layer_tree_widget_->addTopLevelItem(
				sample_points_layer_item_);
		}

		const QString file_name =
			task_state_.sample_path.isEmpty()
			? tr("样本列表")
			: QFileInfo(
				task_state_.sample_path)
			.fileName();

		sample_points_layer_item_->setText(
			0,
			tr("样本点：%1（%2）")
			.arg(file_name)
			.arg(sample_count));

		sample_points_layer_item_->setToolTip(
			0,
			tr("路径：%1\n样本总数：%2")
			.arg(display_path)
			.arg(sample_count));

		sample_points_layer_item_->setData(
			0,
			Qt::UserRole,
			QStringLiteral("sample_points"));

		sample_points_layer_item_->setData(
			0,
			Qt::UserRole + 1,
			task_state_.sample_path);

		sample_points_layer_item_->setData(
			0,
			Qt::UserRole + 2,
			sample_count);

		sample_points_layer_item_->setCheckState(
			0,
			task_state_.sample_layer_visible
			? Qt::Checked
			: Qt::Unchecked);
	}
}

void RemoteSamplingValidator::
RefreshSampleViews() {
	if (export_sample_points_action_ != nullptr) {
		export_sample_points_action_->setEnabled(
			!task_state_.samples.isEmpty());
	}

	if (map_canvas_ == nullptr) {
		return;
	}

	QString display_warning;

	map_canvas_->SetSamplePoints(
		task_state_.samples,
		&display_warning);

	if (!display_warning.isEmpty()) {
		AppendLog(
			tr("[样本][警告] %1")
			.arg(display_warning));
	}

	UpdateSampleLayerNode();
	RefreshSampleTable();
	RefreshSampleStatistics();
	RefreshReviewHistoryTable();

	map_canvas_->SetLayerVisible(
		MapLayerType::kSamplePoints,
		task_state_.sample_layer_visible);

	if (task_state_.samples.isEmpty()) {
		ClearSelectedSample();
		return;
	}

	if (selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size()) {
		selected_sample_index_ = 0;
	}

	map_canvas_->SelectSample(
		selected_sample_index_);

	RefreshSampleTable();
	LoadSelectedSampleIntoForm();
}

bool RemoteSamplingValidator::
SelectSampleIndex(
	int sample_index) {
	if (sample_index < 0 ||
		sample_index >=
		task_state_.samples.size()) {
		return false;
	}

	// 只有真正切换到另一条样本时，
	// 才需要处理当前表单未保存内容。
	if (sample_index != selected_sample_index_ &&
		!MaybeResolveUnsavedReview()) {
		return false;
	}

	selected_sample_index_ =
		sample_index;

	if (sample_table_widget_ != nullptr) {
		is_syncing_sample_selection_ = true;

		{
			QSignalBlocker blocker(
				sample_table_widget_);

			sample_table_widget_->selectRow(
				sample_index);
		}

		is_syncing_sample_selection_ = false;
	}

	if (map_canvas_ != nullptr) {
		map_canvas_->SelectSample(
			sample_index);
	}

	LoadSelectedSampleIntoForm();
	return true;
}

void RemoteSamplingValidator::
HandleMapSampleSelected(
	int sample_index) {
	const int previous_sample_index =
		selected_sample_index_;

	if (!SelectSampleIndex(sample_index)) {
		// 用户选择“取消”时，
		// MapCanvas 已经临时高亮了新点，
		// 所以必须恢复旧高亮。
		if (map_canvas_ != nullptr) {
			map_canvas_->SelectSample(
				previous_sample_index);
		}

		return;
	}

	if (sample_confirmation_page_index_ >= 0 &&
		task_tab_widget_ != nullptr) {
		task_tab_widget_->setCurrentIndex(
			sample_confirmation_page_index_);
	}
}

void RemoteSamplingValidator::
HandleSampleTableSelectionChanged() {
	if (is_syncing_sample_selection_ ||
		sample_table_widget_ == nullptr) {
		return;
	}

	const int current_row =
		sample_table_widget_->currentRow();

	if (current_row < 0) {
		return;
	}

	QTableWidgetItem* id_item =
		sample_table_widget_->item(
			current_row,
			0);

	if (id_item == nullptr) {
		return;
	}

	// RefreshSampleTable() 已经把 sample_index
	// 放进每个单元格的 Qt::UserRole。
	const int requested_sample_index =
		id_item->data(
			Qt::UserRole).toInt();

	const int previous_sample_index =
		selected_sample_index_;

	if (SelectSampleIndex(
		requested_sample_index)) {
		return;
	}

	// 用户取消切换，恢复旧表格行。
	is_syncing_sample_selection_ = true;

	{
		QSignalBlocker blocker(
			sample_table_widget_);

		if (previous_sample_index >= 0 &&
			previous_sample_index <
			task_state_.samples.size()) {
			sample_table_widget_->selectRow(
				previous_sample_index);
		}
		else {
			sample_table_widget_->
				clearSelection();
		}
	}

	is_syncing_sample_selection_ = false;
}

void RemoteSamplingValidator::
HandlePreviousSample() {
	if (selected_sample_index_ <= 0) {
		return;
	}

	SelectSampleIndex(
		selected_sample_index_ - 1);
}

void RemoteSamplingValidator::
HandleNextSample() {
	if (selected_sample_index_ < 0 ||
		selected_sample_index_ + 1 >=
		task_state_.samples.size()) {
		return;
	}

	SelectSampleIndex(
		selected_sample_index_ + 1);
}

sampling::QualityFactors
RemoteSamplingValidator::
BuildQualityFactorsFromForm() const {
	sampling::QualityFactors factors;

	factors.is_very_confident =
		confidence_combo_box_ != nullptr &&
		confidence_combo_box_->
		currentData().toBool();

	factors.has_clear_imagery =
		image_condition_combo_box_ != nullptr &&
		image_condition_combo_box_->
		currentData().toBool();

	const int location_condition =
		location_condition_combo_box_ != nullptr
		? location_condition_combo_box_->
		currentData().toInt()
		: kQualityLocationOrdinary;

	factors.is_pure_location =
		location_condition ==
		kQualityLocationPure;

	factors.has_boundary_or_mixed_pixel =
		location_condition ==
		kQualityLocationBoundaryOrMixed;

	factors.has_consistent_evidence =
		consistent_evidence_check_box_ != nullptr &&
		consistent_evidence_check_box_->
		isChecked();

	factors.has_severe_issue =
		severe_issue_check_box_ != nullptr &&
		severe_issue_check_box_->
		isChecked();

	// 普通备注不能自动判定为严重问题。
	// 严重问题由专门的复选框控制。
	factors.has_invalidating_note = false;

	return factors;
}

void RemoteSamplingValidator::
HandleCalculateQuality() {
	if (selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size() ||
		quality_score_label_ == nullptr ||
		quality_level_combo_box_ == nullptr) {
		return;
	}

	const sampling::QualityAssessment assessment =
		sampling::QualityEvaluator::Evaluate(
			BuildQualityFactorsFromForm());

	quality_score_label_->setText(
		QString::number(
			assessment.quality_score));

	const int quality_index =
		quality_level_combo_box_->findData(
			static_cast<int>(
				assessment.quality_level));

	if (quality_index >= 0) {
		QSignalBlocker blocker(
			quality_level_combo_box_);

		quality_level_combo_box_->
			setCurrentIndex(
				quality_index);
	}

	MarkReviewFormDirty();
}

void RemoteSamplingValidator::
LoadSelectedSampleIntoForm() {
	if (selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size()) {
		ClearSelectedSample();
		return;
	}

	is_loading_review_form_ = true;

	sampling::Sample& sample =
		task_state_.samples[
			selected_sample_index_];

	selected_sample_id_label_->setText(
		QString::number(
			sample.sample_id));

	selected_coordinate_label_->setText(
		tr("X=%1，Y=%2")
		.arg(FormatNumber(sample.x))
		.arg(FormatNumber(sample.y)));

	selected_method_label_->setText(
		sampling::SamplingMethodToString(
			sample.sampling_method));

	sample_value_error_label_->clear();

	// classified_label == -1 表示还没有有效分类值。
	// 打开旧工程的恢复阶段暂时不自动取值，
	// 避免恢复过程产生额外脏状态。
	if (sample.classified_label < 0 &&
		!is_restoring_state_) {
		if (raster_reader_ == nullptr ||
			!raster_reader_->IsOpen()) {
			const QString error_message =
				tr("无法取得原分类值：分类图未打开。");

			sample_value_error_label_->setText(
				error_message);

			AppendLog(
				tr("[样本][错误] sample_id=%1：%2")
				.arg(sample.sample_id)
				.arg(error_message));
		}
		else {
			int classified_label = -1;

			const sampling::OperationResult result =
				raster_reader_->GetValue(
					sample.x,
					sample.y,
					&classified_label);

			if (result.ok) {
				sample.classified_label =
					classified_label;

				InvalidateAccuracyReport(
					tr("样本分类值已变化，"
						"请重新生成精度报告。"));

				MarkDirty();

				AppendLog(
					tr("[样本] sample_id=%1："
						"从分类图取得原分类值 %2。")
					.arg(sample.sample_id)
					.arg(classified_label));

				// classified_label 变化后，
				// 立即更新表格的“原分类”列。
				RefreshSampleTable();
			}
			else {
				const QString error_message =
					tr("原分类取值失败：%1")
					.arg(result.message);

				sample_value_error_label_->setText(
					error_message);

				AppendLog(
					tr("[样本][错误] sample_id=%1，"
						"坐标（%2，%3）取值失败：%4")
					.arg(sample.sample_id)
					.arg(FormatNumber(sample.x))
					.arg(FormatNumber(sample.y))
					.arg(result.message));

				// 失败时不要修改 classified_label。
				// 它继续保持 -1，不能填 0 或其他假值。
			}
		}
	}

	selected_classified_label_->setText(
		sample.classified_label >= 0
		? QString::number(
			sample.classified_label)
		: tr("未取得有效值"));

	ground_truth_label_line_edit_->setText(
		sample.ground_truth_label >= 0
		? QString::number(
			sample.ground_truth_label)
		: QString());

	const int status_index =
		review_status_combo_box_->findData(
			static_cast<int>(
				sample.review_status));

	review_status_combo_box_->setCurrentIndex(
		status_index >= 0
		? status_index
		: 0);
	const int confidence_index =
		confidence_combo_box_->findData(
			sample.is_very_confident);

	confidence_combo_box_->setCurrentIndex(
		confidence_index >= 0
		? confidence_index
		: 0);

	const int image_condition_index =
		image_condition_combo_box_->findData(
			sample.has_clear_imagery);

	image_condition_combo_box_->setCurrentIndex(
		image_condition_index >= 0
		? image_condition_index
		: 0);

	int location_condition =
		kQualityLocationOrdinary;

	if (sample.is_pure_location) {
		location_condition =
			kQualityLocationPure;
	}
	else if (
		sample.has_boundary_or_mixed_pixel) {
		location_condition =
			kQualityLocationBoundaryOrMixed;
	}

	const int location_condition_index =
		location_condition_combo_box_->findData(
			location_condition);

	location_condition_combo_box_->
		setCurrentIndex(
			location_condition_index >= 0
			? location_condition_index
			: 0);

	consistent_evidence_check_box_->
		setChecked(
			sample.has_consistent_evidence);

	severe_issue_check_box_->setChecked(
		sample.has_severe_issue);

	quality_score_label_->setText(
		QString::number(
			sample.quality_score));
	const int quality_index =
		quality_level_combo_box_->findData(
			static_cast<int>(
				sample.quality_level));

	quality_level_combo_box_->setCurrentIndex(
		quality_index >= 0
		? quality_index
		: quality_level_combo_box_->findData(
			static_cast<int>(
				sampling::QualityLevel::kC)));

	review_note_text_edit_->setPlainText(
		sample.note);

	// reviewer 不在 Sample 中，
	// 从该样本最后一条 ReviewRecord 回显。
	QString last_reviewer;

	for (int record_index =
		task_state_.review_records.size() - 1;
		record_index >= 0;
		--record_index) {
		const sampling::ReviewRecord& record =
			task_state_.review_records.at(
				record_index);

		if (record.sample_id ==
			sample.sample_id) {
			last_reviewer =
				record.reviewer;
			break;
		}
	}

	reviewer_line_edit_->setText(
		last_reviewer);

	ground_truth_label_line_edit_->
		setEnabled(true);

	review_status_combo_box_->
		setEnabled(true);

	quality_score_label_->setEnabled(true);
	confidence_combo_box_->setEnabled(true);
	image_condition_combo_box_->setEnabled(true);
	location_condition_combo_box_->setEnabled(true);

	consistent_evidence_check_box_->
		setEnabled(true);

	severe_issue_check_box_->
		setEnabled(true);

	calculate_quality_button_->
		setEnabled(true);

	quality_level_combo_box_->
		setEnabled(true);

	reviewer_line_edit_->setEnabled(true);
	review_note_text_edit_->setEnabled(true);
	save_review_button_->setEnabled(true);

	previous_sample_button_->setEnabled(
		selected_sample_index_ > 0);

	next_sample_button_->setEnabled(
		selected_sample_index_ + 1 <
		task_state_.samples.size());

	is_loading_review_form_ = false;
	review_form_dirty_ = false;
}

void RemoteSamplingValidator::
ClearSelectedSample() {
	selected_sample_index_ = -1;
	review_form_dirty_ = false;
	is_loading_review_form_ = true;

	if (sample_table_widget_ != nullptr) {
		QSignalBlocker blocker(
			sample_table_widget_);

		sample_table_widget_->
			clearSelection();
	}

	if (map_canvas_ != nullptr) {
		map_canvas_->SelectSample(-1);
	}

	if (selected_sample_id_label_ != nullptr) {
		selected_sample_id_label_->setText(
			tr("未选择"));

		selected_coordinate_label_->setText(
			tr("-"));

		selected_method_label_->setText(
			tr("-"));

		selected_classified_label_->setText(
			tr("-"));
	}

	if (sample_value_error_label_ != nullptr) {
		sample_value_error_label_->clear();
	}

	if (ground_truth_label_line_edit_ != nullptr) {
		ground_truth_label_line_edit_->clear();
		ground_truth_label_line_edit_->
			setEnabled(false);
	}

	if (review_status_combo_box_ != nullptr) {
		review_status_combo_box_->
			setCurrentIndex(0);

		review_status_combo_box_->
			setEnabled(false);
	}
	if (quality_score_label_ != nullptr) {
		quality_score_label_->setText(
			tr("-"));

		quality_score_label_->setEnabled(
			false);
	}

	if (confidence_combo_box_ != nullptr) {
		confidence_combo_box_->
			setCurrentIndex(0);

		confidence_combo_box_->
			setEnabled(false);
	}

	if (image_condition_combo_box_ != nullptr) {
		image_condition_combo_box_->
			setCurrentIndex(0);

		image_condition_combo_box_->
			setEnabled(false);
	}

	if (location_condition_combo_box_ != nullptr) {
		const int ordinary_index =
			location_condition_combo_box_->
			findData(
				kQualityLocationOrdinary);

		location_condition_combo_box_->
			setCurrentIndex(
				ordinary_index >= 0
				? ordinary_index
				: 0);

		location_condition_combo_box_->
			setEnabled(false);
	}

	if (consistent_evidence_check_box_ !=
		nullptr) {
		consistent_evidence_check_box_->
			setChecked(false);

		consistent_evidence_check_box_->
			setEnabled(false);
	}

	if (severe_issue_check_box_ != nullptr) {
		severe_issue_check_box_->
			setChecked(false);

		severe_issue_check_box_->
			setEnabled(false);
	}

	if (calculate_quality_button_ != nullptr) {
		calculate_quality_button_->
			setEnabled(false);
	}
	if (quality_level_combo_box_ != nullptr) {
		const int default_quality_index =
			quality_level_combo_box_->findData(
				static_cast<int>(
					sampling::QualityLevel::kC));

		quality_level_combo_box_->setCurrentIndex(
			default_quality_index);

		quality_level_combo_box_->
			setEnabled(false);
	}

	if (reviewer_line_edit_ != nullptr) {
		reviewer_line_edit_->clear();
		reviewer_line_edit_->setEnabled(false);
	}

	if (review_note_text_edit_ != nullptr) {
		review_note_text_edit_->clear();
		review_note_text_edit_->setEnabled(false);
	}

	if (previous_sample_button_ != nullptr) {
		previous_sample_button_->setEnabled(false);
	}

	if (next_sample_button_ != nullptr) {
		next_sample_button_->setEnabled(false);
	}

	if (save_review_button_ != nullptr) {
		save_review_button_->setEnabled(false);
	}

	is_loading_review_form_ = false;
}

void RemoteSamplingValidator::
MarkReviewFormDirty() {
	if (is_loading_review_form_ ||
		selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size()) {
		return;
	}

	review_form_dirty_ = true;
}

bool RemoteSamplingValidator::
MaybeResolveUnsavedReview() {
	if (!review_form_dirty_) {
		return true;
	}

	const QMessageBox::StandardButton choice =
		QMessageBox::warning(
			this,
			tr("确认内容尚未保存"),
			tr("当前样本的确认内容尚未保存。\n"
				"是否先保存？"),
			QMessageBox::Save |
			QMessageBox::Discard |
			QMessageBox::Cancel,
			QMessageBox::Save);

	if (choice == QMessageBox::Save) {
		return SaveCurrentReview();
	}

	if (choice == QMessageBox::Discard) {
		review_form_dirty_ = false;

		// 把界面恢复成 Sample 中真正保存的内容。
		LoadSelectedSampleIntoForm();

		return true;
	}

	return false;
}

bool RemoteSamplingValidator::
SaveCurrentReview() {
	if (selected_sample_index_ < 0 ||
		selected_sample_index_ >=
		task_state_.samples.size()) {
		return false;
	}

	const QString ground_truth_text =
		ground_truth_label_line_edit_->
		text().trimmed();

	bool label_ok = false;

	const int new_label =
		ground_truth_text.toInt(
			&label_ok);

	if (ground_truth_text.isEmpty() ||
		!label_ok ||
		new_label < 0 ||
		!ground_truth_label_line_edit_->
		hasAcceptableInput()) {
		QMessageBox::warning(
			this,
			tr("无法保存确认"),
			tr("ground_truth_label 不能为空，"
				"并且必须是大于或等于 0 的整数。"));

		ground_truth_label_line_edit_->
			setFocus();

		return false;
	}

	sampling::Sample& sample =
		task_state_.samples[
			selected_sample_index_];

	const int sample_id =
		sample.sample_id;

	const int old_label =
		sample.ground_truth_label;

	const auto review_status =
		static_cast<sampling::ReviewStatus>(
			review_status_combo_box_->
			currentData().toInt());

	const auto quality_level =
		static_cast<sampling::QualityLevel>(
			quality_level_combo_box_->
			currentData().toInt());

	const QString reviewer =
		reviewer_line_edit_->
		text().trimmed();

	const QString note =
		review_note_text_edit_->
		toPlainText().trimmed();

	const sampling::QualityFactors factors =
		BuildQualityFactorsFromForm();

	// 先修改副本。B 返回失败时，原 Sample 不受影响。
	sampling::Sample updated_sample =
		sample;

	updated_sample.ground_truth_label =
		new_label;

	updated_sample.review_status =
		review_status;

	updated_sample.note = note;

	updated_sample.is_very_confident =
		factors.is_very_confident;

	updated_sample.is_pure_location =
		factors.is_pure_location;

	updated_sample.has_clear_imagery =
		factors.has_clear_imagery;

	updated_sample.has_consistent_evidence =
		factors.has_consistent_evidence;

	updated_sample.has_boundary_or_mixed_pixel =
		factors.has_boundary_or_mixed_pixel;

	updated_sample.has_severe_issue =
		factors.has_severe_issue;

	sampling::QualityAssessment assessment;

	const sampling::OperationResult
		calculate_result =
		sampling::QualityEvaluator::Apply(
			factors,
			&updated_sample,
			&assessment);

	if (!calculate_result.ok) {
		const QString error_message =
			tr("质量评价失败：%1")
			.arg(calculate_result.message);

		QMessageBox::warning(
			this,
			tr("无法保存确认"),
			error_message);

		AppendLog(
			tr("[质量][错误] sample_id=%1；%2")
			.arg(sample_id)
			.arg(error_message));

		return false;
	}

	// 自动计算分数后，再应用用户当前选择的等级。
	// 因此仍然保留人工指定等级的能力。
	const sampling::OperationResult
		manual_level_result =
		sampling::QualityEvaluator::
		SetManualLevel(
			quality_level,
			&updated_sample);

	if (!manual_level_result.ok) {
		const QString error_message =
			tr("设置人工质量等级失败：%1")
			.arg(manual_level_result.message);

		QMessageBox::warning(
			this,
			tr("无法保存确认"),
			error_message);

		AppendLog(
			tr("[质量][错误] sample_id=%1；%2")
			.arg(sample_id)
			.arg(error_message));

		return false;
	}

	// 两个接口都成功后才提交，避免半成品状态。
	sample = std::move(updated_sample);

	// 追加历史，不能覆盖旧记录。
	sampling::ReviewRecord record;
	record.sample_id = sample_id;
	record.old_label = old_label;
	record.new_label = new_label;
	record.review_status = review_status;
	record.quality_level = quality_level;
	record.reviewer = reviewer;
	record.review_time =
		QDateTime::currentDateTimeUtc();
	record.note = note;

	task_state_.review_records.append(
		record);

	InvalidateAccuracyReport(
		tr("样本确认结果已变化，"
			"请重新生成精度报告。"));

	review_form_dirty_ = false;

	// Sample、ReviewRecord 和报告有效性都属于工程状态。
	MarkDirty();

	// 一次性刷新颜色、表格和统计。
	RefreshSampleViews();

	AppendLog(
		tr("[确认] sample_id=%1；"
			"旧类别=%2；新类别=%3；"
			"状态=%4；质量=%5；确认人=%6")
		.arg(sample_id)
		.arg(old_label)
		.arg(new_label)
		.arg(
			sampling::ReviewStatusToString(
				review_status))
		.arg(
			sampling::QualityLevelToString(
				quality_level))
		.arg(
			reviewer.isEmpty()
			? tr("未填写")
			: reviewer));

	statusBar()->showMessage(
		tr("样本 %1 的确认结果已保存")
		.arg(sample_id),
		5000);

	return true;
}

void RemoteSamplingValidator::HandleLayerItemChanged(
	QTreeWidgetItem* item,
	int column) {
	if (item == nullptr ||
		column != 0 ||
		map_canvas_ == nullptr) {
		return;
	}

	const QString layer_type =
		item->data(
			0,
			Qt::UserRole).toString();

	const bool visible =
		item->checkState(0) == Qt::Checked;

	if (layer_type ==
		QStringLiteral("classification_map")) {
		map_canvas_->SetLayerVisible(
			MapLayerType::kClassificationMap,
			visible);

		task_state_.classification_layer_visible =
			visible;

		MarkDirty();

		AppendLog(
			visible
			? tr("[图层] 分类图已显示。")
			: tr("[图层] 分类图已隐藏。"));
		return;
	}

	if (layer_type ==
		QStringLiteral("study_area")) {
		map_canvas_->SetLayerVisible(
			MapLayerType::kStudyArea,
			visible);

		task_state_.study_area_layer_visible =
			visible;

		MarkDirty();

		AppendLog(
			visible
			? tr("[图层] 研究区已显示。")
			: tr("[图层] 研究区已隐藏。"));
		return;
	}

	if (layer_type ==
		QStringLiteral("sample_points")) {
		map_canvas_->SetLayerVisible(
			MapLayerType::kSamplePoints,
			visible);

		task_state_.sample_layer_visible =
			visible;

		MarkDirty();

		AppendLog(
			visible
			? tr("[图层] 样本点已显示。")
			: tr("[图层] 样本点已隐藏。"));
		return;
	}

}

void RemoteSamplingValidator::HandleCurrentLayerChanged(
	QTreeWidgetItem* current,
	QTreeWidgetItem* /* previous */) {
	if (current == nullptr ||
		map_canvas_ == nullptr) {
		return;
	}

	const QString layer_type =
		current->data(
			0,
			Qt::UserRole).toString();

	if (layer_type ==
		QStringLiteral("classification_map")) {
		map_canvas_->SetActiveLayer(
			MapLayerType::kClassificationMap);

		statusBar()->showMessage(
			tr("当前操作图层：分类图"),
			3000);
		return;
	}

	if (layer_type ==
		QStringLiteral("study_area")) {
		map_canvas_->SetActiveLayer(
			MapLayerType::kStudyArea);

		statusBar()->showMessage(
			tr("当前操作图层：研究区"),
			3000);
		return;
	}

	if (layer_type ==
		QStringLiteral("sample_points")) {
		map_canvas_->SetActiveLayer(
			MapLayerType::kSamplePoints);

		statusBar()->showMessage(
			tr("当前操作图层：样本点"),
			3000);
	}
}

void RemoteSamplingValidator::CheckCoreEnvironment() {
	const sampling::EnvironmentCheckResult result =
		sampling::EnvironmentChecker::Run();
	if (result.ok) {
		AppendLog(tr("[底层] %1").arg(result.message));
		statusBar()->showMessage(tr("底层环境验证通过"));
		return;
	}

	AppendLog(tr("[底层][错误] %1").arg(result.message));
	statusBar()->showMessage(tr("底层环境验证失败"));
}

void RemoteSamplingValidator::CreateActions() {
	const auto create_action =
		[this](const char* object_name, const QString& text) {
		auto* action = new QAction(text, this);
		action->setObjectName(QString::fromLatin1(object_name));
		return action;
		};

	new_task_action_ = create_action("action_new_task", tr("新建任务"));
	open_task_action_ = create_action("action_open_task", tr("打开任务"));
	save_task_action_ = create_action("action_save_task", tr("保存任务"));
	exit_action_ = create_action("action_exit", tr("退出"));

	add_classification_map_action_ =
		create_action("action_add_classification_map", tr("添加分类图"));
	add_study_area_action_ =
		create_action(
			"action_add_study_area",
			tr("添加研究区"));

	import_sample_points_action_ =
		create_action(
			"action_import_sample_points",
			tr("导入样本点"));
	export_sample_points_action_ =
		create_action(
			"action_export_sample_points",
			tr("导出样本 CSV"));
	export_sample_points_action_->setEnabled(false);

	zoom_in_action_ =
		create_action(
			"action_zoom_in",
			tr("放大"));

	zoom_out_action_ =
		create_action(
			"action_zoom_out",
			tr("缩小"));

	pan_action_ =
		create_action(
			"action_pan",
			tr("平移"));

	fit_classification_action_ =
		create_action(
			"action_fit_classification",
			tr("缩放至分类图"));

	fit_study_area_action_ =
		create_action(
			"action_fit_study_area",
			tr("缩放至研究区"));

	about_action_ =
		create_action(
			"action_about",
			tr("关于"));

	// 平移是一个模式，必须允许选中和取消选中。
	pan_action_->setCheckable(true);

	// 没有收到对应显示数据前不能执行范围缩放。
	fit_classification_action_->setEnabled(false);
	fit_study_area_action_->setEnabled(false);

	new_task_action_->setShortcut(QKeySequence::New);
	open_task_action_->setShortcut(QKeySequence::Open);
	save_task_action_->setShortcut(QKeySequence::Save);
	exit_action_->setShortcut(QKeySequence::Quit);
	zoom_in_action_->setShortcut(QKeySequence::ZoomIn);
	zoom_out_action_->setShortcut(QKeySequence::ZoomOut);

	connect(exit_action_, &QAction::triggered, this, &QWidget::close);
	connect(
		new_task_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleNewTask);

	connect(
		open_task_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleOpenTask);

	connect(
		save_task_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleSaveTask);
	connect(
		add_classification_map_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::HandleAddClassificationMap);
	connect(
		add_study_area_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::HandleAddStudyArea);
	connect(
		import_sample_points_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleImportSamplePoints);
	connect(
		export_sample_points_action_,
		&QAction::triggered,
		this,
		&RemoteSamplingValidator::
		HandleExportSamplePoints);
	connect(about_action_, &QAction::triggered,
		this, &RemoteSamplingValidator::ShowAboutDialog);
}

void RemoteSamplingValidator::CreateCentralArea() {
	auto* central_layout = new QHBoxLayout(ui_->centralWidget);
	central_layout->setContentsMargins(0, 0, 0, 0);
	central_layout->setSpacing(0);

	main_splitter_ = new QSplitter(Qt::Horizontal, ui_->centralWidget);
	main_splitter_->setObjectName("main_splitter");
	central_layout->addWidget(main_splitter_);

	map_canvas_ = new MapCanvas(main_splitter_);
	map_canvas_->setObjectName("map_canvas");
	main_splitter_->addWidget(map_canvas_);
	map_canvas_->SetSampleSelectedCallback(
		[this](int sample_index) {
			HandleMapSampleSelected(
				sample_index);
		});

	connect(
		zoom_in_action_,
		&QAction::triggered,
		map_canvas_,
		&MapCanvas::ZoomIn);

	connect(
		zoom_out_action_,
		&QAction::triggered,
		map_canvas_,
		&MapCanvas::ZoomOut);

	connect(
		pan_action_,
		&QAction::toggled,
		map_canvas_,
		&MapCanvas::SetPanEnabled);

	connect(
		fit_classification_action_,
		&QAction::triggered,
		this,
		[this]() {
			if (map_canvas_ == nullptr) {
				return;
			}

			map_canvas_->FitToLayer(
				MapLayerType::kClassificationMap);
		});

	connect(
		fit_study_area_action_,
		&QAction::triggered,
		this,
		[this]() {
			if (map_canvas_ == nullptr) {
				return;
			}

			map_canvas_->FitToLayer(
				MapLayerType::kStudyArea);
		});

	task_tab_widget_ = new QTabWidget();
	task_tab_widget_->setObjectName("task_tab_widget");
	task_tab_widget_->setMinimumWidth(500);
	task_tab_widget_->setDocumentMode(true);

	auto* task_home_page = new QWidget(task_tab_widget_);
	task_home_page->setObjectName("task_home_page");

	auto* task_home_layout =
		new QVBoxLayout(task_home_page);
	task_home_layout->setContentsMargins(24, 24, 24, 24);
	task_home_layout->setSpacing(16);

	auto* task_home_title_label =
		new QLabel(
			tr("自动化遥感抽样验证"),
			task_home_page);
	task_home_title_label->setStyleSheet(
		"QLabel { font-size: 22px; font-weight: bold; }");

	auto* task_home_flow_label =
		new QLabel(
			tr("推荐操作流程\n\n"
				"1. 在“数据导入”中加载分类图和研究区。\n"
				"2. 在“抽样设计”中选择方法并生成样本。\n"
				"3. 在“样本确认”中填写真实类别和质量信息。\n"
				"4. 在“精度评价”中生成并导出精度报告。\n"
				"5. 保存工程并重新打开，检查任务状态是否完整恢复。\n"
				"6. 需要处理多个研究区时使用“批处理”。"),
			task_home_page);
	task_home_flow_label->setWordWrap(true);
	task_home_flow_label->setTextInteractionFlags(
		Qt::TextSelectableByMouse);
	task_home_flow_label->setStyleSheet(
		"QLabel {"
		" padding: 16px;"
		" border: 1px solid #d0d0d0;"
		" background: #fafafa;"
		" font-size: 14px;"
		"}");

	auto* task_home_tip_label =
		new QLabel(
			tr("提示：文件读取、抽样或导出失败时，软件会保留上一次成功结果，"
				"详细原因可在日志窗口查看。"),
			task_home_page);
	task_home_tip_label->setWordWrap(true);
	task_home_tip_label->setStyleSheet(
		"QLabel { color: #555555; }");

	task_home_layout->addWidget(task_home_title_label);
	task_home_layout->addWidget(task_home_flow_label);
	task_home_layout->addWidget(task_home_tip_label);
	task_home_layout->addStretch();

	task_tab_widget_->addTab(
		task_home_page,
		tr("任务首页"));
	auto* data_import_page = new QWidget(task_tab_widget_);
	data_import_page->setObjectName("data_import_page");

	auto* data_import_layout =
		new QVBoxLayout(data_import_page);
	data_import_layout->setContentsMargins(16, 16, 16, 16);
	data_import_layout->setSpacing(8);

	auto* classification_title =
		new QLabel(tr("分类图信息"), data_import_page);
	classification_title->setStyleSheet(
		"QLabel { font-size: 16px; font-weight: bold; }");

	classification_metadata_tree_widget_ =
		new QTreeWidget(data_import_page);
	classification_metadata_tree_widget_->setObjectName(
		"classification_metadata_tree_widget");
	classification_metadata_tree_widget_->setColumnCount(2);
	classification_metadata_tree_widget_->setHeaderLabels(
		QStringList() << tr("属性") << tr("值"));
	classification_metadata_tree_widget_->setRootIsDecorated(false);
	classification_metadata_tree_widget_->setAlternatingRowColors(true);
	classification_metadata_tree_widget_->header()->setSectionResizeMode(
		0, QHeaderView::ResizeToContents);
	classification_metadata_tree_widget_->header()->setSectionResizeMode(
		1, QHeaderView::Stretch);

	auto* initial_item =
		new QTreeWidgetItem(classification_metadata_tree_widget_);
	initial_item->setText(0, tr("状态"));
	initial_item->setText(1, tr("尚未加载分类图"));

	auto* study_area_title =
		new QLabel(tr("研究区信息"), data_import_page);

	study_area_title->setStyleSheet(
		"QLabel { font-size: 16px; font-weight: bold; }");

	study_area_metadata_tree_widget_ =
		new QTreeWidget(data_import_page);

	study_area_metadata_tree_widget_->setObjectName(
		"study_area_metadata_tree_widget");

	study_area_metadata_tree_widget_->setColumnCount(2);

	study_area_metadata_tree_widget_->setHeaderLabels(
		QStringList() << tr("属性") << tr("值"));

	study_area_metadata_tree_widget_->setRootIsDecorated(false);

	study_area_metadata_tree_widget_->setAlternatingRowColors(true);

	study_area_metadata_tree_widget_->header()->setSectionResizeMode(
		0,
		QHeaderView::ResizeToContents);

	study_area_metadata_tree_widget_->header()->setSectionResizeMode(
		1,
		QHeaderView::Stretch);

	auto* study_area_initial_item =
		new QTreeWidgetItem(
			study_area_metadata_tree_widget_);

	study_area_initial_item->setText(
		0,
		tr("状态"));

	study_area_initial_item->setText(
		1,
		tr("尚未加载研究区"));

	auto* sample_title =
		new QLabel(
			tr("样本点信息"),
			data_import_page);

	sample_title->setStyleSheet(
		"QLabel { font-size: 16px; "
		"font-weight: bold; }");

	sample_metadata_tree_widget_ =
		new QTreeWidget(
			data_import_page);

	sample_metadata_tree_widget_->
		setObjectName(
			"sample_metadata_tree_widget");

	sample_metadata_tree_widget_->
		setColumnCount(2);

	sample_metadata_tree_widget_->
		setHeaderLabels(
			QStringList()
			<< tr("属性")
			<< tr("值"));

	sample_metadata_tree_widget_->
		setRootIsDecorated(false);

	sample_metadata_tree_widget_->
		setAlternatingRowColors(true);

	sample_metadata_tree_widget_->
		header()->setSectionResizeMode(
			0,
			QHeaderView::ResizeToContents);

	sample_metadata_tree_widget_->
		header()->setSectionResizeMode(
			1,
			QHeaderView::Stretch);

	auto* sample_initial_item =
		new QTreeWidgetItem(
			sample_metadata_tree_widget_);

	sample_initial_item->setText(
		0,
		tr("状态"));

	sample_initial_item->setText(
		1,
		tr("尚未导入样本点"));

	data_import_layout->addWidget(
		classification_title);

	data_import_layout->addWidget(
		classification_metadata_tree_widget_);

	data_import_layout->addWidget(
		study_area_title);

	data_import_layout->addWidget(
		study_area_metadata_tree_widget_);

	data_import_layout->addWidget(
		sample_title);

	data_import_layout->addWidget(
		sample_metadata_tree_widget_);

	data_import_layout->setStretchFactor(
		classification_metadata_tree_widget_,
		1);

	data_import_layout->setStretchFactor(
		study_area_metadata_tree_widget_,
		1);

	data_import_layout->setStretchFactor(
		sample_metadata_tree_widget_,
		1);

	data_import_page_index_ =
		task_tab_widget_->addTab(
			data_import_page,
			tr("数据导入"));
	CreateSamplingDesignPage();
	CreateSampleConfirmationPage();
	CreateAccuracyEvaluationPage();
	CreateBatchProcessingPage();

	task_tab_widget_->setCurrentIndex(0);

	connect(
		task_tab_widget_,
		&QTabWidget::currentChanged,
		this,
		[this](int index) {
			if (is_restoring_state_) {
				return;
			}

			task_state_.current_page_index =
				index;

			MarkDirty();
		});

	main_splitter_->addWidget(task_tab_widget_);
	main_splitter_->setStretchFactor(0, 1);
	main_splitter_->setStretchFactor(1, 3);
	main_splitter_->setSizes({ 320, 900 });
}

void RemoteSamplingValidator::
CreateAccuracyEvaluationPage() {
	auto* page =
		new QWidget(task_tab_widget_);

	page->setObjectName(
		"accuracy_evaluation_page");

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(
		12, 12, 12, 12);

	page_layout->setSpacing(8);

	auto* top_layout =
		new QHBoxLayout();

	auto* title_label =
		new QLabel(
			tr("精度评价报告"),
			page);

	title_label->setStyleSheet(
		"QLabel { font-size: 16px; "
		"font-weight: bold; }");

	generate_accuracy_report_button_ =
		new QPushButton(
			tr("生成精度报告"),
			page);

	generate_accuracy_report_button_->
		setObjectName(
			"generate_accuracy_report_button");

	export_accuracy_report_button_ =
		new QPushButton(
			tr("导出精度报告"),
			page);

	export_accuracy_report_button_->
		setObjectName(
			"export_accuracy_report_button");

	top_layout->addWidget(title_label);
	top_layout->addStretch();
	top_layout->addWidget(
		generate_accuracy_report_button_);
	top_layout->addWidget(
		export_accuracy_report_button_);

	page_layout->addLayout(top_layout);

	accuracy_empty_state_label_ =
		new QLabel(
			tr("暂无有效精度报告。"
				"请先完成样本确认并生成报告。"),
			page);

	accuracy_empty_state_label_->
		setObjectName(
			"accuracy_empty_state_label");

	accuracy_empty_state_label_->
		setAlignment(Qt::AlignCenter);

	accuracy_empty_state_label_->
		setWordWrap(true);

	accuracy_empty_state_label_->
		setStyleSheet(
			"QLabel { color: #777777; "
			"font-size: 14px; "
			"padding: 12px; }");

	page_layout->addWidget(
		accuracy_empty_state_label_);

	auto* summary_group_box =
		new QGroupBox(
			tr("总体摘要"),
			page);

	auto* summary_layout =
		new QVBoxLayout(
			summary_group_box);

	accuracy_summary_label_ =
		new QLabel(
			tr("总体精度：—　Kappa：—"),
			summary_group_box);

	accuracy_summary_label_->
		setObjectName(
			"accuracy_summary_label");

	accuracy_summary_label_->
		setWordWrap(true);

	summary_layout->addWidget(
		accuracy_summary_label_);

	page_layout->addWidget(
		summary_group_box);

	auto* matrix_title_label =
		new QLabel(
			tr("混淆矩阵"
				"（行为真实类别，列为分类类别）"),
			page);

	matrix_title_label->setStyleSheet(
		"QLabel { font-weight: bold; }");

	page_layout->addWidget(
		matrix_title_label);

	confusion_matrix_table_widget_ =
		new QTableWidget(page);

	confusion_matrix_table_widget_->
		setObjectName(
			"confusion_matrix_table_widget");

	confusion_matrix_table_widget_->
		setEditTriggers(
			QAbstractItemView::NoEditTriggers);

	confusion_matrix_table_widget_->
		setSelectionMode(
			QAbstractItemView::SingleSelection);

	confusion_matrix_table_widget_->
		setAlternatingRowColors(true);
	confusion_matrix_table_widget_->
		setWordWrap(false);

	confusion_matrix_table_widget_->
		setTextElideMode(Qt::ElideNone);

	confusion_matrix_table_widget_->
		setHorizontalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	confusion_matrix_table_widget_->
		setVerticalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	confusion_matrix_table_widget_->
		horizontalHeader()->setStretchLastSection(false);

	confusion_matrix_table_widget_->
		horizontalHeader()->setMinimumSectionSize(70);

	confusion_matrix_table_widget_->
		verticalHeader()->setMinimumSectionSize(28);

	page_layout->addWidget(
		confusion_matrix_table_widget_,
		2);

	auto* class_metrics_title_label =
		new QLabel(
			tr("每类指标"),
			page);

	class_metrics_title_label->setStyleSheet(
		"QLabel { font-weight: bold; }");

	page_layout->addWidget(
		class_metrics_title_label);

	class_accuracy_table_widget_ =
		new QTableWidget(page);

	class_accuracy_table_widget_->
		setObjectName(
			"class_accuracy_table_widget");

	class_accuracy_table_widget_->
		setColumnCount(5);

	class_accuracy_table_widget_->
		setHorizontalHeaderLabels(
			QStringList()
			<< tr("类别")
			<< tr("用户精度")
			<< tr("生产者精度")
			<< tr("样本数")
			<< tr("错误数"));

	class_accuracy_table_widget_->
		setEditTriggers(
			QAbstractItemView::NoEditTriggers);

	class_accuracy_table_widget_->
		setSelectionBehavior(
			QAbstractItemView::SelectRows);

	class_accuracy_table_widget_->
		setAlternatingRowColors(true);

	class_accuracy_table_widget_->
		setSortingEnabled(true);

	class_accuracy_table_widget_->
		setWordWrap(false);

	class_accuracy_table_widget_->
		setTextElideMode(Qt::ElideNone);

	class_accuracy_table_widget_->
		setHorizontalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	class_accuracy_table_widget_->
		setVerticalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	class_accuracy_table_widget_->
		verticalHeader()->setVisible(false);

	class_accuracy_table_widget_->
		horizontalHeader()->setStretchLastSection(false);

	class_accuracy_table_widget_->
		horizontalHeader()->setMinimumSectionSize(80);

	class_accuracy_table_widget_->
		horizontalHeader()->setSectionResizeMode(
			QHeaderView::ResizeToContents);

	page_layout->addWidget(
		class_accuracy_table_widget_,
		1);

	connect(
		generate_accuracy_report_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleGenerateAccuracyReport);
	connect(
		export_accuracy_report_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleExportAccuracyReport);

	task_tab_widget_->addTab(
		page,
		tr("精度评价"));

	RefreshAccuracyEvaluationPage();
}

void RemoteSamplingValidator::
RefreshAccuracyEvaluationPage() {
	if (accuracy_empty_state_label_ == nullptr ||
		accuracy_summary_label_ == nullptr ||
		confusion_matrix_table_widget_ == nullptr ||
		class_accuracy_table_widget_ == nullptr ||
		generate_accuracy_report_button_ == nullptr ||
		export_accuracy_report_button_ == nullptr) {
		return;
	}

	// 无样本时也允许点击，让用户得到明确原因，
	// 同时便于覆盖第 19 天的无样本错误路径。
	generate_accuracy_report_button_->setEnabled(true);

	const bool has_report_data =
		HasAccuracyReportData(
			task_state_.accuracy_report);

	export_accuracy_report_button_->setEnabled(
		has_report_data &&
		task_state_.has_valid_accuracy_report);

	if (!has_report_data) {
		accuracy_empty_state_label_->setVisible(true);
		accuracy_empty_state_label_->setStyleSheet(
			"QLabel { color: #777777; "
			"font-size: 14px; padding: 12px; }");

		accuracy_summary_label_->setText(
			tr("总体精度：—　Kappa：—"));

		confusion_matrix_table_widget_->clear();
		confusion_matrix_table_widget_->setRowCount(0);
		confusion_matrix_table_widget_->setColumnCount(0);

		class_accuracy_table_widget_->clearContents();
		class_accuracy_table_widget_->setRowCount(0);
		return;
	}

	if (!task_state_.has_valid_accuracy_report) {
		accuracy_empty_state_label_->setVisible(true);
		accuracy_empty_state_label_->setText(
			tr("当前显示的是旧报告，"
				"样本已经发生变化，请重新生成。"));
		accuracy_empty_state_label_->setStyleSheet(
			"QLabel { color: #b00020; "
			"font-size: 14px; font-weight: bold; "
			"padding: 12px; }");
	}
	else {
		accuracy_empty_state_label_->setVisible(false);
	}

	DisplayAccuracyReport(
		task_state_.accuracy_report);
}

void RemoteSamplingValidator::
DisplayAccuracyReport(
	const sampling::AccuracyReport& report) {
	if (confusion_matrix_table_widget_ ==
		nullptr ||
		class_accuracy_table_widget_ ==
		nullptr ||
		accuracy_summary_label_ ==
		nullptr) {
		return;
	}

	const int class_count =
		report.class_list.size();

	// 只验证 B 返回的数据结构，不计算任何精度公式。
	if (class_count <= 0 ||
		report.confusion_matrix.size() !=
		class_count) {
		ClearAccuracyReport(
			tr("报告结构无效：类别列表或"
				"混淆矩阵为空。"));
		return;
	}

	for (const QVector<int>& matrix_row :
		report.confusion_matrix) {
		if (matrix_row.size() !=
			class_count) {
			ClearAccuracyReport(
				tr("报告结构无效："
					"混淆矩阵不是方阵。"));
			return;
		}
	}

	const QString generate_time =
		FormatLocalDateTime(
			report.generate_time,
			tr("未知"));

	// 直接显示 B 返回的总体精度和 Kappa，
	// 不乘 100，不重新计算。
	accuracy_summary_label_->setText(
		tr("总体精度：%1　Kappa：%2\n"
			"总样本数：%3　精度有效样本：%4　"
			"生成时间：%5")
		.arg(FormatAccuracyMetric(
			report.overall_accuracy))
		.arg(FormatAccuracyMetric(
			report.kappa))
		.arg(report.total_samples)
		.arg(report.confirmed_samples)
		.arg(generate_time));

	// clear() 后重新设置完整尺寸和表头，
	// 保证第二次显示时整体替换，而不是追加。
	confusion_matrix_table_widget_->clear();

	confusion_matrix_table_widget_->
		setRowCount(class_count);

	confusion_matrix_table_widget_->
		setColumnCount(class_count);

	QStringList classified_class_labels;
	QStringList ground_truth_class_labels;

	for (int class_id : report.class_list) {
		const QString class_text =
			AccuracyClassDisplayText(
				report,
				class_id);

		classified_class_labels.append(
			tr("分类：%1").arg(class_text));

		ground_truth_class_labels.append(
			tr("真实：%1").arg(class_text));
	}

	confusion_matrix_table_widget_->
		setHorizontalHeaderLabels(
			classified_class_labels);

	confusion_matrix_table_widget_->
		setVerticalHeaderLabels(
			ground_truth_class_labels);

	for (int class_index = 0;
		class_index < report.class_list.size();
		++class_index) {
		const int class_id =
			report.class_list.at(class_index);

		const QString class_text =
			AccuracyClassDisplayText(
				report,
				class_id);

		QTableWidgetItem* horizontal_item =
			confusion_matrix_table_widget_->
			horizontalHeaderItem(class_index);

		QTableWidgetItem* vertical_item =
			confusion_matrix_table_widget_->
			verticalHeaderItem(class_index);

		if (horizontal_item != nullptr) {
			horizontal_item->setToolTip(
				tr("分类结果类别：%1")
				.arg(class_text));
		}

		if (vertical_item != nullptr) {
			vertical_item->setToolTip(
				tr("真实类别：%1")
				.arg(class_text));
		}
	}

	for (int row = 0;
		row < class_count;
		++row) {
		for (int column = 0;
			column < class_count;
			++column) {
			const int value =
				report.confusion_matrix
				.at(row)
				.at(column);

			auto* item =
				new QTableWidgetItem(
					QString::number(value));

			item->setTextAlignment(
				Qt::AlignCenter);

			item->setToolTip(
				tr("真实类别：%1\n"
					"分类类别：%2\n"
					"样本数：%3")
				.arg(
					AccuracyClassDisplayText(
						report,
						report.class_list.at(row)))
				.arg(
					AccuracyClassDisplayText(
						report,
						report.class_list.at(column)))
				.arg(value));

			confusion_matrix_table_widget_->
				setItem(
					row,
					column,
					item);
		}
	}

	confusion_matrix_table_widget_->
		horizontalHeader()->
		setSectionResizeMode(
			QHeaderView::ResizeToContents);
	confusion_matrix_table_widget_->
		verticalHeader()->setSectionResizeMode(
			QHeaderView::ResizeToContents);

	const bool sorting_enabled =
		class_accuracy_table_widget_->
		isSortingEnabled();

	// 填表时必须暂时关闭排序，否则 setItem() 过程中
	// 行可能移动，导致不同列写进错误的类别行。
	class_accuracy_table_widget_->
		setSortingEnabled(false);

	class_accuracy_table_widget_->
		clearContents();

	class_accuracy_table_widget_->
		setRowCount(class_count);

	for (int row = 0;
		row < class_count;
		++row) {
		const int class_id =
			report.class_list.at(row);

		qint64 sample_count = 0;

		for (int value :
		report.confusion_matrix.at(row)) {
			sample_count += value;
		}

		const qint64 correct_count =
			report.confusion_matrix
			.at(row)
			.at(row);

		const qint64 error_count =
			qMax<qint64>(
				0,
				sample_count - correct_count);

		const bool has_user_accuracy =
			report.user_accuracy.contains(class_id);

		const bool has_producer_accuracy =
			report.producer_accuracy.contains(class_id);

		const double user_accuracy_value =
			has_user_accuracy
			? report.user_accuracy.value(class_id)
			: 0.0;

		const double producer_accuracy_value =
			has_producer_accuracy
			? report.producer_accuracy.value(class_id)
			: 0.0;

		const QString class_text =
			AccuracyClassDisplayText(
				report,
				class_id);

		auto* class_item =
			new SortableNumericTableWidgetItem(
				class_text,
				class_id);

		auto* user_accuracy_item =
			new SortableNumericTableWidgetItem(
				has_user_accuracy
				? FormatAccuracyMetric(
					user_accuracy_value)
				: tr("—"),
				user_accuracy_value,
				has_user_accuracy);

		auto* producer_accuracy_item =
			new SortableNumericTableWidgetItem(
				has_producer_accuracy
				? FormatAccuracyMetric(
					producer_accuracy_value)
				: tr("—"),
				producer_accuracy_value,
				has_producer_accuracy);

		auto* sample_count_item =
			new SortableNumericTableWidgetItem(
				QString::number(sample_count),
				static_cast<double>(sample_count));

		auto* error_count_item =
			new SortableNumericTableWidgetItem(
				QString::number(error_count),
				static_cast<double>(error_count));

		const QList<QTableWidgetItem*> items = {
			class_item,
			user_accuracy_item,
			producer_accuracy_item,
			sample_count_item,
			error_count_item,
		};

		for (QTableWidgetItem* item : items) {
			item->setTextAlignment(
				Qt::AlignCenter);
		}

		class_item->setToolTip(
			tr("类别：%1")
			.arg(class_text));

		user_accuracy_item->setToolTip(
			has_user_accuracy
			? tr("用户精度：%1")
			.arg(FormatAccuracyMetric(
				user_accuracy_value))
			: tr("该类别的分类结果列合计为 0，"
				"用户精度无定义。"));

		producer_accuracy_item->setToolTip(
			has_producer_accuracy
			? tr("生产者精度：%1")
			.arg(FormatAccuracyMetric(
				producer_accuracy_value))
			: tr("该类别的真实类别行合计为 0，"
				"生产者精度无定义。"));

		sample_count_item->setToolTip(
			tr("真实类别为 %1 的样本总数：%2")
			.arg(class_text)
			.arg(sample_count));

		error_count_item->setToolTip(
			tr("真实类别为 %1、但分类错误的样本数：%2")
			.arg(class_text)
			.arg(error_count));

		class_accuracy_table_widget_->
			setItem(row, 0, class_item);

		class_accuracy_table_widget_->
			setItem(row, 1, user_accuracy_item);

		class_accuracy_table_widget_->
			setItem(row, 2, producer_accuracy_item);

		class_accuracy_table_widget_->
			setItem(row, 3, sample_count_item);

		class_accuracy_table_widget_->
			setItem(row, 4, error_count_item);
	}

	class_accuracy_table_widget_->
		setSortingEnabled(sorting_enabled);
}

void RemoteSamplingValidator::
InvalidateAccuracyReport(
	const QString& reason) {
	const bool had_report =
		HasAccuracyReportData(
			task_state_.accuracy_report);

	// 保留旧报告对象，但不再允许它被视为当前有效报告。
	task_state_.has_valid_accuracy_report =
		false;

	RefreshAccuracyEvaluationPage();

	if (accuracy_empty_state_label_ != nullptr &&
		!reason.trimmed().isEmpty()) {
		accuracy_empty_state_label_->setText(
			tr("旧报告已失效：%1")
			.arg(reason));
	}

	if (had_report) {
		AppendLog(
			tr("[精度评价][旧报告] %1")
			.arg(reason));

		statusBar()->showMessage(
			tr("旧精度报告已失效，请重新生成"),
			5000);
	}
}

void RemoteSamplingValidator::
ClearAccuracyReport(
	const QString& reason) {
	task_state_.accuracy_report =
		sampling::AccuracyReport();

	task_state_.has_valid_accuracy_report =
		false;

	task_state_.report_path.clear();

	RefreshAccuracyEvaluationPage();

	if (accuracy_empty_state_label_ != nullptr &&
		!reason.trimmed().isEmpty()) {
		accuracy_empty_state_label_->setText(
			reason);
	}
}

void RemoteSamplingValidator::
HandleGenerateAccuracyReport() {
	if (task_state_.samples.isEmpty()) {
		QMessageBox::warning(
			this,
			tr("无法生成精度报告"),
			tr("当前任务没有样本。"));

		AppendLog(
			tr("[精度评价][错误] 当前任务没有样本。"));

		statusBar()->showMessage(
			tr("精度报告生成失败：没有样本"),
			5000);
		return;
	}

	const AccuracySampleSelection selection =
		SelectSamplesForAccuracy(
			task_state_.samples);

	const QString filter_summary =
		tr("有效=%1；排除 Pending=%2；"
			"无效 ground_truth_label=%3；"
			"质量 E=%4；无效 classified_label=%5")
		.arg(selection.eligible_samples.size())
		.arg(selection.pending_count)
		.arg(selection.invalid_ground_truth_count)
		.arg(selection.quality_e_count)
		.arg(selection.invalid_classified_label_count);

	AppendLog(
		tr("[精度评价] 样本过滤完成；%1")
		.arg(filter_summary));

	if (selection.eligible_samples.isEmpty()) {
		const QString message =
			tr("没有符合精度评价规则的样本。\n\n%1")
			.arg(filter_summary);

		QMessageBox::warning(
			this,
			tr("无法生成精度报告"),
			message);

		AppendLog(
			tr("[精度评价][错误] %1")
			.arg(message));

		statusBar()->showMessage(
			tr("精度报告生成失败：没有有效确认样本"),
			5000);
		return;
	}

	// 失败提示只能更新提示、日志和状态栏，
	// 不能修改 task_state_.accuracy_report。
	const auto show_generation_failure =
		[this](const QString& message) {
		QMessageBox::critical(
			this,
			tr("精度报告生成失败"),
			message);

		AppendLog(
			tr("[精度评价][错误] %1")
			.arg(message));

		statusBar()->showMessage(
			tr("精度报告生成失败，已保留旧报告"),
			5000);
		};

	sampling::AccuracyReport next_report;

	const sampling::OperationResult result =
		RequestAccuracyReportFromStudentB(
			selection.eligible_samples,
			&next_report);

	if (!result.ok) {
		// 不调用 InvalidateAccuracyReport()，
		// 不清空旧报告，也不提交 next_report。
		show_generation_failure(result.message);
		return;
	}

	// 这些是 A 掌握的任务元数据。
	next_report.task_name =
		task_state_.task_name;
	next_report.raster_path =
		task_state_.classification_map_path;
	next_report.roi_path =
		task_state_.study_area_path;
	next_report.sampling_method =
		ResolveSampleSetSamplingMethod(
			selection.eligible_samples);
	next_report.total_samples =
		task_state_.samples.size();
	next_report.confirmed_samples =
		selection.eligible_samples.size();

	if (!next_report.generate_time.isValid()) {
		next_report.generate_time =
			QDateTime::currentDateTimeUtc();
	}

	QString report_error;

	// 先完整验证临时报告。验证失败仍保留旧报告。
	if (!ValidateAccuracyReport(
		next_report,
		selection.eligible_samples.size(),
		&report_error)) {
		show_generation_failure(
			tr("同学 B 返回的报告结构无效：%1")
			.arg(report_error));
		return;
	}

	// 只有 B 成功且报告结构完整后，才能一次性提交。
	task_state_.accuracy_report =
		std::move(next_report);

	task_state_.has_valid_accuracy_report =
		true;

	task_state_.report_path.clear();

	// 一次刷新摘要、矩阵和分类指标。
	RefreshAccuracyEvaluationPage();
	MarkDirty();

	AppendLog(
		tr("[精度评价] 报告生成成功；"
			"总样本数=%1；精度有效样本=%2；"
			"总体精度=%3；Kappa=%4")
		.arg(task_state_.accuracy_report.total_samples)
		.arg(task_state_.accuracy_report.confirmed_samples)
		.arg(FormatAccuracyMetric(
			task_state_.accuracy_report.overall_accuracy))
		.arg(FormatAccuracyMetric(
			task_state_.accuracy_report.kappa)));

	statusBar()->showMessage(
		tr("精度报告生成成功，有效样本 %1 个")
		.arg(
			task_state_.accuracy_report.confirmed_samples),
		5000);
}

void RemoteSamplingValidator::
HandleExportAccuracyReport() {
	if (!task_state_.has_valid_accuracy_report ||
		!HasAccuracyReportData(
			task_state_.accuracy_report)) {
		QMessageBox::warning(
			this,
			tr("无法导出精度报告"),
			tr("当前没有有效的精度报告，"
				"请先重新生成报告。"));
		return;
	}

	QString initial_path;

	if (!task_state_.report_path.isEmpty()) {
		initial_path =
			task_state_.report_path;
	}
	else if (!current_project_path_.isEmpty()) {
		initial_path =
			QFileInfo(current_project_path_)
			.absolutePath();
	}

	QString file_path =
		QFileDialog::getSaveFileName(
			this,
			tr("导出精度报告"),
			initial_path,
			tr("CSV (*.csv)"));

	// 用户取消时不写日志、不修改 report_path，
	// 也不改变报告有效状态。
	if (file_path.isEmpty()) {
		return;
	}

	if (!file_path.endsWith(
		QStringLiteral(".csv"),
		Qt::CaseInsensitive)) {
		file_path +=
			QStringLiteral(".csv");
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	const sampling::OperationResult result =
		sampling::ReportExporter::ExportCsv(
			task_state_.accuracy_report,
			absolute_path);

	if (!result.ok) {
		QMessageBox::critical(
			this,
			tr("精度报告导出失败"),
			tr("无法导出到：\n%1\n\n原因：%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		AppendLog(
			tr("[精度评价][错误] 报告导出失败；"
				"路径=%1；原因=%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		statusBar()->showMessage(
			tr("精度报告导出失败"),
			5000);

		// 失败时不能更新 report_path。
		return;
	}

	// 只有文件写入并提交成功后，才更新工程状态。
	task_state_.report_path =
		absolute_path;

	MarkDirty();

	const QString display_path =
		QDir::toNativeSeparators(
			absolute_path);

	AppendLog(
		tr("[精度评价] 报告导出成功：%1")
		.arg(display_path));

	statusBar()->showMessage(
		tr("精度报告已导出：%1")
		.arg(display_path),
		5000);
}

sampling::OperationResult
RemoteSamplingValidator::
RequestAccuracyReportFromStudentB(
	const QVector<sampling::Sample>& samples,
	sampling::AccuracyReport* report) const {
	if (report == nullptr) {
		return sampling::OperationResult::Fail(
			tr("精度报告输出指针为空。"));
	}

	if (samples.isEmpty()) {
		return sampling::OperationResult::Fail(
			tr("当前没有可用于精度评价的样本。"));
	}

	for (const sampling::Sample& sample : samples) {
		if (!IsSampleEligibleForAccuracy(sample)) {
			return sampling::OperationResult::Fail(
				tr("A 内部过滤错误：传给 B 的样本中"
					"仍包含不符合精度规则的记录。"));
		}
	}

	return sampling::AccuracyCalculator::Calculate(
		samples,
		report);
}

void RemoteSamplingValidator::
CreateBatchProcessingPage() {
	auto* page =
		new QWidget(task_tab_widget_);

	page->setObjectName(
		"batch_processing_page");

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(
		12, 12, 12, 12);

	page_layout->setSpacing(8);

	auto* description_label =
		new QLabel(
			tr("可以一次选择多个研究区。"
				"每条任务写入独立的任务子目录，避免输出覆盖。"
				"任务表实时显示 B 返回的 0–100% 进度；"
				"单条任务失败不会中断后续任务。"),
			page);

	description_label->setWordWrap(true);
	page_layout->addWidget(description_label);

	auto* edit_button_layout =
		new QHBoxLayout();

	add_batch_task_button_ =
		new QPushButton(
			tr("添加任务"),
			page);

	remove_batch_task_button_ =
		new QPushButton(
			tr("移除任务"),
			page);

	clear_queued_batch_tasks_button_ =
		new QPushButton(
			tr("清空未运行任务"),
			page);

	add_batch_task_button_->setObjectName(
		"add_batch_task_button");

	remove_batch_task_button_->setObjectName(
		"remove_batch_task_button");

	clear_queued_batch_tasks_button_->setObjectName(
		"clear_queued_batch_tasks_button");

	edit_button_layout->addWidget(
		add_batch_task_button_);

	edit_button_layout->addWidget(
		remove_batch_task_button_);

	edit_button_layout->addWidget(
		clear_queued_batch_tasks_button_);

	edit_button_layout->addStretch();

	page_layout->addLayout(
		edit_button_layout);

	batch_task_table_widget_ =
		new QTableWidget(page);

	batch_task_table_widget_->setObjectName(
		"batch_task_table_widget");

	batch_task_table_widget_->setColumnCount(
		kBatchTaskColumnCount);

	batch_task_table_widget_->
		setHorizontalHeaderLabels(
			QStringList()
			<< tr("任务编号")
			<< tr("任务类型")
			<< tr("输入文件")
			<< tr("输出文件")
			<< tr("状态")
			<< tr("进度")
			<< tr("样本数量")
			<< tr("完成时间")
			<< tr("错误信息"));

	batch_task_table_widget_->
		setSelectionBehavior(
			QAbstractItemView::SelectRows);

	batch_task_table_widget_->
		setSelectionMode(
			QAbstractItemView::SingleSelection);

	// 参数和路径不允许直接在表格中修改。
	// 因而运行中的任务也不可能被修改参数。
	batch_task_table_widget_->
		setEditTriggers(
			QAbstractItemView::NoEditTriggers);

	batch_task_table_widget_->
		setAlternatingRowColors(true);

	batch_task_table_widget_->
		setWordWrap(false);

	// 路径过长时保留开头和文件名，
	// 例如 C:\Users\...\roi_a.geojson。
	batch_task_table_widget_->
		setTextElideMode(
			Qt::ElideMiddle);

	batch_task_table_widget_->
		setHorizontalScrollMode(
			QAbstractItemView::ScrollPerPixel);

	batch_task_table_widget_->
		setSortingEnabled(false);

	batch_task_table_widget_->
		verticalHeader()->setVisible(false);

	auto* batch_header =
		batch_task_table_widget_->
		horizontalHeader();

	// 所有列允许用户手动拖动宽度，
	// 避免多个 Stretch 列互相挤压。
	batch_header->setSectionResizeMode(
		QHeaderView::Interactive);

	batch_header->setMinimumSectionSize(60);
	batch_header->setStretchLastSection(false);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskIdColumn,
		85);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskTypeColumn,
		110);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskInputColumn,
		260);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskOutputColumn,
		300);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskStatusColumn,
		75);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskProgressColumn,
		70);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskSampleCountColumn,
		95);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskCompletionTimeColumn,
		180);

	batch_task_table_widget_->setColumnWidth(
		kBatchTaskErrorColumn,
		300);

	page_layout->addWidget(
		batch_task_table_widget_,
		1);

	auto* run_button_layout =
		new QHBoxLayout();

	start_batch_tasks_button_ =
		new QPushButton(
			tr("开始执行"),
			page);

	retry_failed_batch_tasks_button_ =
		new QPushButton(
			tr("重试失败"),
			page);

	show_batch_error_button_ =
		new QPushButton(
			tr("查看错误详情"),
			page);

	start_batch_tasks_button_->setObjectName(
		"start_batch_tasks_button");

	retry_failed_batch_tasks_button_->setObjectName(
		"retry_failed_batch_tasks_button");

	show_batch_error_button_->setObjectName(
		"show_batch_error_button");

	run_button_layout->addWidget(
		start_batch_tasks_button_);

	run_button_layout->addWidget(
		retry_failed_batch_tasks_button_);

	run_button_layout->addStretch();

	run_button_layout->addWidget(
		show_batch_error_button_);

	page_layout->addLayout(
		run_button_layout);

	connect(
		add_batch_task_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleAddBatchTasks);

	connect(
		remove_batch_task_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleRemoveBatchTask);

	connect(
		clear_queued_batch_tasks_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleClearQueuedBatchTasks);

	connect(
		start_batch_tasks_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleStartBatchTasks);

	connect(
		retry_failed_batch_tasks_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleRetryFailedBatchTasks);

	connect(
		show_batch_error_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleShowBatchError);

	connect(
		batch_task_table_widget_,
		&QTableWidget::itemSelectionChanged,
		this,
		[this]() {
			UpdateBatchButtons();
		});

	task_tab_widget_->addTab(
		page,
		tr("批处理"));

	UpdateBatchButtons();
}

void RemoteSamplingValidator::
HandleAddBatchTasks() {
	if (is_batch_running_) {
		return;
	}

	const QStringList input_paths =
		QFileDialog::getOpenFileNames(
			this,
			tr("选择多个研究区"),
			QString(),
			tr("研究区文件 "
				"(*.shp *.geojson *.json *.gpkg);;"
				"ESRI Shapefile (*.shp);;"
				"GeoJSON (*.geojson *.json);;"
				"GeoPackage (*.gpkg);;"
				"所有文件 (*.*)"));

	// 取消第一个文件对话框时不创建任何任务。
	if (input_paths.isEmpty()) {
		return;
	}

	const QString output_directory =
		QFileDialog::getExistingDirectory(
			this,
			tr("选择批处理输出目录"),
			QString(),
			QFileDialog::ShowDirsOnly |
			QFileDialog::DontResolveSymlinks);

	// 即使已经选择了输入文件，取消输出目录对话框
	// 也不能创建半成品或空任务。
	if (output_directory.isEmpty()) {
		return;
	}

	const QString absolute_output_directory =
		QDir(output_directory).absolutePath();

	for (const QString& input_path : input_paths) {
		AddBatchTaskRow(
			QFileInfo(input_path)
			.absoluteFilePath(),
			absolute_output_directory);
	}

	UpdateBatchButtons();

	statusBar()->showMessage(
		tr("已添加 %1 条批处理任务")
		.arg(input_paths.size()),
		5000);
}

void RemoteSamplingValidator::
AddBatchTaskRow(
	const QString& input_path,
	const QString& output_directory) {
	if (batch_task_table_widget_ == nullptr) {
		return;
	}

	const int task_id =
		next_batch_task_id_++;

	QString base_name =
		QFileInfo(input_path)
		.completeBaseName();

	if (base_name.isEmpty()) {
		base_name =
			QStringLiteral("roi");
	}

	// B 的单任务调用总是生成 001_xxx_samples.csv。
	// 因此用 A 的永久任务编号创建独立目录，避免输出覆盖。
	const QString task_directory_name =
		QStringLiteral("task_%1")
		.arg(
			task_id,
			6,
			10,
			QLatin1Char('0'));

	const QString task_output_directory =
		QDir(output_directory)
		.filePath(task_directory_name);

	const QString output_file_name =
		QStringLiteral("001_%1_samples.csv")
		.arg(base_name);

	const QString output_path =
		QDir(task_output_directory)
		.filePath(output_file_name);

	const int row =
		batch_task_table_widget_->rowCount();

	batch_task_table_widget_->
		insertRow(row);

	auto* id_item =
		new QTableWidgetItem(
			QString::number(task_id));

	id_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskIdColumn,
		id_item);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskTypeColumn,
		new QTableWidgetItem(
			tr("研究区抽样")));

	auto* input_item =
		new QTableWidgetItem(input_path);

	input_item->setToolTip(input_path);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskInputColumn,
		input_item);

	auto* output_item =
		new QTableWidgetItem(output_path);

	output_item->setToolTip(output_path);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskOutputColumn,
		output_item);

	auto* status_item =
		new QTableWidgetItem();

	status_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskStatusColumn,
		status_item);

	auto* progress_item =
		new QTableWidgetItem();

	progress_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskProgressColumn,
		progress_item);

	auto* sample_count_item =
		new QTableWidgetItem();

	sample_count_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskSampleCountColumn,
		sample_count_item);

	auto* completion_time_item =
		new QTableWidgetItem();

	completion_time_item->setTextAlignment(
		Qt::AlignCenter);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskCompletionTimeColumn,
		completion_time_item);

	batch_task_table_widget_->setItem(
		row,
		kBatchTaskErrorColumn,
		new QTableWidgetItem());

	SetBatchTaskStatus(
		row,
		sampling::BatchTaskStatus::kQueued,
		0,
		QString());
}

int RemoteSamplingValidator::
FindBatchTaskRow(
	int task_id) const {
	if (batch_task_table_widget_ == nullptr) {
		return -1;
	}

	for (int row = 0;
		row < batch_task_table_widget_->rowCount();
		++row) {
		const QTableWidgetItem* id_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskIdColumn);

		if (id_item != nullptr &&
			id_item->text().toInt() == task_id) {
			return row;
		}
	}

	return -1;
}

sampling::BatchTaskStatus
RemoteSamplingValidator::
BatchTaskStatusAt(
	int row) const {
	if (batch_task_table_widget_ == nullptr ||
		row < 0 ||
		row >=
		batch_task_table_widget_->rowCount()) {
		return sampling::BatchTaskStatus::kFailed;
	}

	const QTableWidgetItem* status_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskStatusColumn);

	if (status_item == nullptr) {
		return sampling::BatchTaskStatus::kFailed;
	}

	return static_cast<
		sampling::BatchTaskStatus>(
			status_item->data(
				kBatchTaskStatusRole)
			.toInt());
}

QString RemoteSamplingValidator::
BatchTaskStatusText(
	sampling::BatchTaskStatus status) const {
	switch (status) {
	case sampling::BatchTaskStatus::kQueued:
		return tr("排队");

	case sampling::BatchTaskStatus::kRunning:
		return tr("运行");

	case sampling::BatchTaskStatus::kCompleted:
		return tr("完成");

	case sampling::BatchTaskStatus::kFailed:
		return tr("失败");
	}

	return tr("未知");
}

void RemoteSamplingValidator::
SetBatchTaskStatus(
	int row,
	sampling::BatchTaskStatus status,
	int progress,
	const QString& error_message) {
	if (batch_task_table_widget_ == nullptr ||
		row < 0 ||
		row >= batch_task_table_widget_->rowCount()) {
		return;
	}

	QTableWidgetItem* status_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskStatusColumn);

	QTableWidgetItem* progress_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskProgressColumn);

	QTableWidgetItem* error_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskErrorColumn);

	if (status_item == nullptr ||
		progress_item == nullptr ||
		error_item == nullptr) {
		return;
	}

	const sampling::BatchTaskStatus current_status =
		BatchTaskStatusAt(row);

	// 迟到的排队事件不能把运行或完成任务改回排队。
	// 失败任务重试时允许 Failed -> Queued。
	if (status ==
		sampling::BatchTaskStatus::kQueued &&
		(current_status ==
			sampling::BatchTaskStatus::kRunning ||
			current_status ==
			sampling::BatchTaskStatus::kCompleted)) {
		return;
	}

	// 终态之后忽略迟到的运行事件。
	if (status ==
		sampling::BatchTaskStatus::kRunning &&
		(current_status ==
			sampling::BatchTaskStatus::kCompleted ||
			current_status ==
			sampling::BatchTaskStatus::kFailed)) {
		return;
	}

	const int bounded_progress =
		qBound(0, progress, 100);

	const int current_progress =
		progress_item->data(
			kBatchTaskProgressRole)
		.toInt();

	const int displayed_progress =
		status == sampling::BatchTaskStatus::kQueued
		? 0
		: qMax(
			current_progress,
			bounded_progress);

	status_item->setData(
		kBatchTaskStatusRole,
		static_cast<int>(status));

	status_item->setText(
		BatchTaskStatusText(status));

	progress_item->setData(
		kBatchTaskProgressRole,
		displayed_progress);

	progress_item->setText(
		tr("%1%")
		.arg(displayed_progress));

	error_item->setText(error_message);
	error_item->setToolTip(error_message);

	UpdateBatchButtons();
}

void RemoteSamplingValidator::
ApplyBatchTaskResult(
	int row,
	bool completed,
	const QString& output_path,
	int sample_count,
	const QString& completion_time,
	const QString& error_message) {
	if (batch_task_table_widget_ == nullptr ||
		row < 0 ||
		row >=
		batch_task_table_widget_->rowCount()) {
		return;
	}

	QTableWidgetItem* output_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskOutputColumn);

	QTableWidgetItem* sample_count_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskSampleCountColumn);

	QTableWidgetItem* completion_time_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskCompletionTimeColumn);

	if (output_item == nullptr ||
		sample_count_item == nullptr ||
		completion_time_item == nullptr) {
		return;
	}

	// B 返回的路径才是真实生成路径。
	output_item->setText(output_path);
	output_item->setToolTip(output_path);

	sample_count_item->setText(
		QString::number(
			qMax(0, sample_count)));

	completion_time_item->setText(
		completion_time);

	SetBatchTaskStatus(
		row,
		completed
		? sampling::BatchTaskStatus::kCompleted
		: sampling::BatchTaskStatus::kFailed,
		100,
		error_message);
}

void RemoteSamplingValidator::
HandleRemoveBatchTask() {
	if (batch_task_table_widget_ == nullptr) {
		return;
	}

	const int row =
		batch_task_table_widget_->currentRow();

	if (row < 0) {
		return;
	}

	const sampling::BatchTaskStatus status =
		BatchTaskStatusAt(row);

	if (status !=
		sampling::BatchTaskStatus::kQueued &&
		status !=
		sampling::BatchTaskStatus::kFailed) {
		QMessageBox::warning(
			this,
			tr("不能移除任务"),
			tr("只能移除排队或失败任务。"));

		return;
	}

	batch_task_table_widget_->removeRow(row);
	UpdateBatchButtons();
}

void RemoteSamplingValidator::
HandleClearQueuedBatchTasks() {
	if (batch_task_table_widget_ == nullptr ||
		is_batch_running_) {
		return;
	}

	// 从后向前删除，避免前面的行号发生变化。
	for (int row =
		batch_task_table_widget_->rowCount() - 1;
		row >= 0;
		--row) {
		if (BatchTaskStatusAt(row) ==
			sampling::BatchTaskStatus::kQueued) {
			batch_task_table_widget_->
				removeRow(row);
		}
	}

	// 不重置 next_batch_task_id_，从而保证后续编号不重复。
	UpdateBatchButtons();
}

void RemoteSamplingValidator::
HandleStartBatchTasks() {
	if (is_batch_running_ ||
		batch_thread_ != nullptr ||
		batch_task_table_widget_ == nullptr) {
		return;
	}

	sampling::SamplingParameters parameters;
	QStringList errors;

	// false：批处理不要求分层/整群预览已经刷新。
	// 第二个 false：不要求当前单研究区已加载，
	// 因为每行任务都有自己的研究区路径。
	if (!ValidateSamplingParameters(
		&parameters,
		&errors,
		false,
		false)) {
		QMessageBox::warning(
			this,
			tr("无法开始批处理"),
			errors.join(QStringLiteral("\n")));

		return;
	}

	const auto method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	QVector<BatchWorkerTask> worker_tasks;

	for (int row = 0;
		row <
		batch_task_table_widget_->rowCount();
		++row) {
		if (BatchTaskStatusAt(row) !=
			sampling::BatchTaskStatus::kQueued) {
			continue;
		}

		const QTableWidgetItem* id_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskIdColumn);

		const QTableWidgetItem* input_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskInputColumn);

		const QTableWidgetItem* output_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskOutputColumn);

		if (id_item == nullptr ||
			input_item == nullptr ||
			output_item == nullptr) {
			continue;
		}

		BatchWorkerTask task;
		task.task_id =
			id_item->text().toInt();
		task.input_path =
			input_item->text();
		task.planned_output_path =
			output_item->text();
		task.output_directory =
			QFileInfo(
				task.planned_output_path)
			.absolutePath();

		worker_tasks.append(task);
	}

	if (worker_tasks.isEmpty()) {
		QMessageBox::information(
			this,
			tr("没有待执行任务"),
			tr("当前没有处于排队状态的任务。"));

		return;
	}

	// 工作线程只持有只读指针。
	// 批处理期间禁止替换 raster_reader_。
	const sampling::RasterReader* raster_reader =
		raster_reader_.get();

	is_batch_running_ = true;
	UpdateBatchButtons();
	RefreshSamplingDesign();

	batch_thread_ =
		QThread::create(
			[this,
			worker_tasks,
			raster_reader,
			method,
			parameters]() {
				for (
					const BatchWorkerTask& task :
					worker_tasks) {
					// 中断只能发生在两条任务之间。
					// 当前 B 的 Run() 内部不可取消。
					if (QThread::currentThread()->
						isInterruptionRequested()) {
						break;
					}

					// 只把 GUI 修改排队回 GUI 线程。
					QMetaObject::invokeMethod(
						this,
						[this, task]() {
							statusBar()->showMessage(
								tr("正在执行批处理任务 %1……")
								.arg(task.task_id));

							AppendLog(
								tr("[批处理][任务 %1] "
									"开始执行")
								.arg(task.task_id));
						},
						Qt::QueuedConnection);

					QVector<
						sampling::BatchSamplingTask>
						core_tasks;

					// A 按任务 ID 逐条调用 B，便于单条失败后继续执行，
					// 并为每条任务保留独立输出和错误详情。
					const sampling::OperationResult result =
						sampling::BatchSampler::Run(
							raster_reader,
							QStringList()
							<< task.input_path,
							task.output_directory,
							method,
							parameters,
							&core_tasks,
							[this, task](
								const sampling::BatchSamplingTask&
								progress_task) {
									sampling::BatchTaskStatus ui_status =
										progress_task.status;

									int ui_progress =
										qBound(
											0,
											progress_task.progress,
											100);

									// B 的 100% 终态先显示为运行 99%。
									// A 完成输出回读校验后再提交最终完成/失败状态。
									if (ui_status ==
										sampling::BatchTaskStatus::
										kCompleted ||
										ui_status ==
										sampling::BatchTaskStatus::
										kFailed) {
										ui_status =
											sampling::BatchTaskStatus::
											kRunning;

										ui_progress =
											qMin(ui_progress, 99);
									}

									QMetaObject::invokeMethod(
										this,
										[this,
										task_id = task.task_id,
										ui_status,
										ui_progress]() {
											const int row =
												FindBatchTaskRow(
													task_id);

											if (row < 0) {
												return;
											}

											SetBatchTaskStatus(
												row,
												ui_status,
												ui_progress,
												QString());

											if (ui_status ==
												sampling::BatchTaskStatus::
												kRunning) {
												statusBar()->showMessage(
													tr("任务 %1：%2%")
													.arg(task_id)
													.arg(ui_progress));
											}
										},
										Qt::QueuedConnection);
							});

					bool completed = false;
					int sample_count = 0;

					QString output_path =
						task.planned_output_path;

					QString error_message;

					if (!core_tasks.isEmpty()) {
						const sampling::
							BatchSamplingTask&
							core_task =
							core_tasks.first();

						completed =
							core_task.status ==
							sampling::
							BatchTaskStatus::
							kCompleted;

						sample_count =
							core_task.sample_count;

						if (!core_task.output_path
							.isEmpty()) {
							output_path =
								core_task.output_path;
						}

						error_message =
							core_task.error_message;
					}
					if (completed) {
						QVector<sampling::Sample>
							verified_samples;

						const sampling::OperationResult
							verification_result =
							sampling::SampleIo::ImportCsv(
								output_path,
								&verified_samples);

						if (!verification_result.ok) {
							completed = false;

							error_message =
								tr("输出文件回读校验失败：%1")
								.arg(
									verification_result.message);
						}
						else if (verified_samples.size() !=
							sample_count) {
							completed = false;

							error_message =
								tr("输出样本数不一致："
									"B 返回 %1，文件实际包含 %2。")
								.arg(sample_count)
								.arg(verified_samples.size());
						}
						else {
							QString validation_error;

							if (!ValidateGeneratedSamples(
								method,
								verified_samples,
								&validation_error)) {
								completed = false;

								error_message =
									tr("输出样本内容无效：%1")
									.arg(validation_error);
							}
						}
					}
					if (!completed &&
						error_message.isEmpty()) {
						error_message =
							result.message.isEmpty()
							? tr("批处理失败，"
								"B 未返回错误信息。")
							: result.message;
					}

					const QString completion_time =
						FormatLocalDateTime(
							QDateTime::currentDateTime(),
							QStringLiteral("-"));

					QMetaObject::invokeMethod(
						this,
						[this,
						task,
						completed,
						output_path,
						sample_count,
						completion_time,
						error_message]() {
							const int row =
								FindBatchTaskRow(
									task.task_id);

							if (row < 0) {
								AppendLog(
									tr("[批处理][内部错误] "
										"找不到任务 %1 对应的表格行")
									.arg(task.task_id));

								return;
							}

							ApplyBatchTaskResult(
								row,
								completed,
								output_path,
								sample_count,
								completion_time,
								error_message);

							if (completed) {
								statusBar()->showMessage(
									tr("任务 %1 完成，"
										"样本数 %2")
									.arg(task.task_id)
									.arg(sample_count),
									5000);

								AppendLog(
									tr("[批处理][任务 %1] "
										"完成；样本数=%2；"
										"输出=%3")
									.arg(task.task_id)
									.arg(sample_count)
									.arg(output_path));
							}
							else {
								statusBar()->showMessage(
									tr("任务 %1 失败，"
										"继续执行后续任务")
									.arg(task.task_id),
									5000);

								AppendLog(
									tr("[批处理][任务 %1]"
										"[错误] %2")
									.arg(task.task_id)
									.arg(error_message));
							}
						},
						Qt::QueuedConnection);
				}
			});

	QThread* const started_thread =
		batch_thread_;

	started_thread->setObjectName(
		"batch_sampling_thread");

	// 让主窗口最终拥有线程对象。
	// 析构前仍然必须先 wait()。
	started_thread->setParent(this);

	connect(
		started_thread,
		&QThread::finished,
		this,
		[this, started_thread]() {
			if (batch_thread_ !=
				started_thread) {
				return;
			}

			batch_thread_ = nullptr;
			is_batch_running_ = false;

			UpdateBatchButtons();
			RefreshSamplingDesign();

			statusBar()->showMessage(
				tr("批处理队列执行结束"),
				5000);

			started_thread->deleteLater();
		});

	started_thread->start();
}

void RemoteSamplingValidator::
HandleRetryFailedBatchTasks() {
	if (batch_task_table_widget_ == nullptr ||
		is_batch_running_) {
		return;
	}

	bool has_retried_task = false;

	for (int row = 0;
		row <
		batch_task_table_widget_->rowCount();
		++row) {
		if (BatchTaskStatusAt(row) !=
			sampling::BatchTaskStatus::kFailed) {
			continue;
		}

		QTableWidgetItem* sample_count_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskSampleCountColumn);

		QTableWidgetItem* completion_time_item =
			batch_task_table_widget_->item(
				row,
				kBatchTaskCompletionTimeColumn);

		if (sample_count_item != nullptr) {
			sample_count_item->setText(
				QString());
		}

		if (completion_time_item != nullptr) {
			completion_time_item->setText(
				QString());
		}

		// 先明确恢复成排队状态，再重新开始执行。
		// 输出路径继续保留。
		SetBatchTaskStatus(
			row,
			sampling::BatchTaskStatus::kQueued,
			0,
			QString());

		has_retried_task = true;
	}

	if (has_retried_task) {
		HandleStartBatchTasks();
	}
}

void RemoteSamplingValidator::
HandleShowBatchError() {
	if (batch_task_table_widget_ == nullptr) {
		return;
	}

	const int row =
		batch_task_table_widget_->currentRow();

	if (row < 0) {
		return;
	}

	const QTableWidgetItem* error_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskErrorColumn);

	if (error_item == nullptr) {
		QMessageBox::information(
			this,
			tr("错误详情"),
			tr("所选任务没有错误信息。"));

		return;
	}

	const QString error_text =
		error_item->text();

	if (error_text.isEmpty()) {
		QMessageBox::information(
			this,
			tr("错误详情"),
			tr("所选任务没有错误信息。"));

		return;
	}

	const QTableWidgetItem* task_id_item =
		batch_task_table_widget_->item(
			row,
			kBatchTaskIdColumn);

	const QString task_id =
		task_id_item == nullptr
		? tr("未知")
		: task_id_item->text();

	QDialog error_dialog(this);

	error_dialog.setWindowTitle(
		tr("任务 %1 的错误详情")
		.arg(task_id));

	error_dialog.resize(720, 360);

	auto* dialog_layout =
		new QVBoxLayout(&error_dialog);

	auto* prompt_label =
		new QLabel(
			tr("完整错误字符串："),
			&error_dialog);

	auto* error_text_edit =
		new QPlainTextEdit(
			&error_dialog);

	error_text_edit->setReadOnly(true);

	error_text_edit->setLineWrapMode(
		QPlainTextEdit::NoWrap);

	// setPlainText 不做截断，用户还能全选复制。
	error_text_edit->setPlainText(
		error_text);

	auto* button_box =
		new QDialogButtonBox(
			QDialogButtonBox::Ok,
			&error_dialog);

	connect(
		button_box,
		&QDialogButtonBox::accepted,
		&error_dialog,
		&QDialog::accept);

	dialog_layout->addWidget(
		prompt_label);

	dialog_layout->addWidget(
		error_text_edit,
		1);

	dialog_layout->addWidget(
		button_box);

	error_dialog.exec();
}

void RemoteSamplingValidator::
UpdateBatchButtons() {
	if (batch_task_table_widget_ == nullptr) {
		return;
	}

	bool has_queued_task = false;
	bool has_failed_task = false;

	for (int row = 0;
		row <
		batch_task_table_widget_->rowCount();
		++row) {
		const sampling::BatchTaskStatus status =
			BatchTaskStatusAt(row);

		has_queued_task =
			has_queued_task ||
			status ==
			sampling::BatchTaskStatus::kQueued;

		has_failed_task =
			has_failed_task ||
			status ==
			sampling::BatchTaskStatus::kFailed;
	}

	const int selected_row =
		batch_task_table_widget_->currentRow();

	const bool has_selected_row =
		selected_row >= 0;

	bool can_remove_selected = false;
	bool selected_has_error = false;

	if (has_selected_row) {
		const sampling::BatchTaskStatus status =
			BatchTaskStatusAt(selected_row);

		can_remove_selected =
			status ==
			sampling::BatchTaskStatus::kQueued ||
			status ==
			sampling::BatchTaskStatus::kFailed;

		const QTableWidgetItem* error_item =
			batch_task_table_widget_->item(
				selected_row,
				kBatchTaskErrorColumn);

		selected_has_error =
			error_item != nullptr &&
			!error_item->text().isEmpty();
	}

	add_batch_task_button_->setEnabled(
		!is_batch_running_);

	remove_batch_task_button_->setEnabled(
		!is_batch_running_ &&
		can_remove_selected);

	clear_queued_batch_tasks_button_->setEnabled(
		!is_batch_running_ &&
		has_queued_task);

	start_batch_tasks_button_->setEnabled(
		!is_batch_running_ &&
		has_queued_task);

	retry_failed_batch_tasks_button_->setEnabled(
		!is_batch_running_ &&
		has_failed_task);

	show_batch_error_button_->setEnabled(
		has_selected_row &&
		selected_has_error);

	// 批处理期间禁止工程切换，防止清空任务表或替换工作线程
	// 正在读取的分类图、研究区和抽样参数。
	if (new_task_action_ != nullptr) {
		new_task_action_->setEnabled(
			!is_batch_running_);
	}

	if (open_task_action_ != nullptr) {
		open_task_action_->setEnabled(
			!is_batch_running_);
	}

	// worker 正在读取 raster_reader_ 时，
	// 禁止替换分类图。
	if (add_classification_map_action_ != nullptr) {
		add_classification_map_action_->setEnabled(
			!is_batch_running_);
	}

	// 参数已经在开始执行时复制进 worker。
	// 运行期间锁定，避免界面显示与实际执行参数不一致。
	if (sampling_method_combo_box_ != nullptr) {
		sampling_method_combo_box_->setEnabled(
			!is_batch_running_ &&
			!is_sampling_busy_);
	}

	if (sampling_parameter_stack_ != nullptr) {
		sampling_parameter_stack_->setEnabled(
			!is_batch_running_ &&
			!is_sampling_busy_);
	}
}

void RemoteSamplingValidator::
CreateSamplingDesignPage() {
	auto* page = new QWidget(task_tab_widget_);
	page->setObjectName("sampling_design_page");

	auto* outer_layout = new QVBoxLayout(page);
	outer_layout->setContentsMargins(0, 0, 0, 0);
	outer_layout->setSpacing(0);

	auto* scroll_area = new QScrollArea(page);
	scroll_area->setWidgetResizable(true);
	scroll_area->setHorizontalScrollBarPolicy(
		Qt::ScrollBarAsNeeded);
	scroll_area->setVerticalScrollBarPolicy(
		Qt::ScrollBarAsNeeded);

	auto* content_widget =
		new QWidget(scroll_area);

	auto* page_layout =
		new QVBoxLayout(content_widget);

	page_layout->setContentsMargins(16, 16, 16, 16);
	page_layout->setSpacing(12);

	scroll_area->setWidget(content_widget);
	outer_layout->addWidget(scroll_area);

	auto* method_group_box =
		new QGroupBox(tr("抽样方法"), content_widget);

	auto* method_layout =
		new QFormLayout(method_group_box);

	sampling_method_combo_box_ =
		new QComboBox(method_group_box);

	sampling_method_combo_box_->setObjectName(
		"sampling_method_combo_box");

	sampling_method_combo_box_->addItem(
		tr("简单随机抽样"),
		static_cast<int>(
			sampling::SamplingMethod::kSimpleRandom));

	sampling_method_combo_box_->addItem(
		tr("系统抽样"),
		static_cast<int>(
			sampling::SamplingMethod::kSystematic));

	sampling_method_combo_box_->addItem(
		tr("分层随机抽样"),
		static_cast<int>(
			sampling::SamplingMethod::kStratified));

	sampling_method_combo_box_->addItem(
		tr("整群抽样"),
		static_cast<int>(
			sampling::SamplingMethod::kCluster));

	method_layout->addRow(
		tr("抽样方法："),
		sampling_method_combo_box_);

	auto* parameters_group_box =
		new QGroupBox(tr("方法参数"), content_widget);

	auto* parameters_layout =
		new QVBoxLayout(parameters_group_box);

	sampling_parameter_stack_ =
		new QStackedWidget(parameters_group_box);

	sampling_parameter_stack_->setObjectName(
		"sampling_parameter_stack");

	sampling_parameter_stack_->setMinimumHeight(380);
	sampling_parameter_stack_->setSizePolicy(
		QSizePolicy::Preferred,
		QSizePolicy::MinimumExpanding);

	auto* simple_random_page =
		new QWidget(sampling_parameter_stack_);

	auto* simple_random_layout =
		new QFormLayout(simple_random_page);

	sample_count_line_edit_ =
		new QLineEdit(simple_random_page);

	sample_count_line_edit_->setObjectName(
		"sample_count_line_edit");

	sample_count_line_edit_->setText(
		QStringLiteral("100"));

	sample_count_line_edit_->setPlaceholderText(
		tr("例如：100"));

	sample_count_line_edit_->setToolTip(
		tr("必须是 1～2147483647 之间的整数。"));

	simple_random_seed_line_edit_ =
		new QLineEdit(simple_random_page);

	simple_random_seed_line_edit_->setObjectName(
		"simple_random_seed_line_edit");

	simple_random_seed_line_edit_->setText(
		QStringLiteral("1"));

	simple_random_seed_line_edit_->setPlaceholderText(
		tr("例如：1"));

	simple_random_seed_line_edit_->setToolTip(
		tr("允许范围：0～4294967295。"
			"相同数据和相同种子应得到相同结果。"));

	simple_random_layout->addRow(
		tr("样本数量（个）："),
		sample_count_line_edit_);

	simple_random_layout->addRow(
		tr("随机种子（无单位）："),
		simple_random_seed_line_edit_);

	sampling_parameter_stack_->addWidget(
		simple_random_page);

	auto* systematic_page =
		new QWidget(sampling_parameter_stack_);

	auto* systematic_layout =
		new QFormLayout(systematic_page);

	x_spacing_line_edit_ =
		new QLineEdit(systematic_page);

	x_spacing_line_edit_->setObjectName(
		"x_spacing_line_edit");

	x_spacing_line_edit_->setText(
		QStringLiteral("1000"));

	x_spacing_line_edit_->setPlaceholderText(
		tr("例如：1000"));

	x_spacing_line_edit_->setToolTip(
		tr("必须大于 0，单位与分类图坐标系一致。"));

	y_spacing_line_edit_ =
		new QLineEdit(systematic_page);

	y_spacing_line_edit_->setObjectName(
		"y_spacing_line_edit");

	y_spacing_line_edit_->setText(
		QStringLiteral("1000"));

	y_spacing_line_edit_->setPlaceholderText(
		tr("例如：1000"));

	y_spacing_line_edit_->setToolTip(
		tr("必须大于 0，单位与分类图坐标系一致。"));

	random_start_offset_check_box_ =
		new QCheckBox(
			tr("使用随机起点偏移"),
			systematic_page);

	random_start_offset_check_box_->setObjectName(
		"random_start_offset_check_box");

	random_start_offset_check_box_->setChecked(true);

	random_start_offset_check_box_->setToolTip(
		tr("选中后，由 B 根据随机种子分别生成 X/Y 起点偏移；"
			"A 不计算偏移。"));

	systematic_seed_line_edit_ =
		new QLineEdit(systematic_page);

	systematic_seed_line_edit_->setObjectName(
		"systematic_seed_line_edit");

	systematic_seed_line_edit_->setText(
		QStringLiteral("1"));

	systematic_seed_line_edit_->setPlaceholderText(
		tr("例如：1"));

	systematic_seed_line_edit_->setToolTip(
		tr("允许范围：0～4294967295。"));

	systematic_layout->addRow(
		tr("X 间距（坐标单位）："),
		x_spacing_line_edit_);

	systematic_layout->addRow(
		tr("Y 间距（坐标单位）："),
		y_spacing_line_edit_);

	systematic_layout->addRow(
		tr("起点偏移："),
		random_start_offset_check_box_);

	systematic_layout->addRow(
		tr("随机种子（无单位）："),
		systematic_seed_line_edit_);

	sampling_parameter_stack_->addWidget(
		systematic_page);

	sampling_parameter_stack_->addWidget(
		CreateStratifiedSamplingPage());

	sampling_parameter_stack_->addWidget(
		CreateClusterSamplingPage());

	parameters_layout->addWidget(
		sampling_parameter_stack_);

	auto* summary_group_box =
		new QGroupBox(tr("参数摘要"), content_widget);

	auto* summary_layout =
		new QVBoxLayout(summary_group_box);

	sampling_summary_label_ =
		new QLabel(summary_group_box);

	sampling_summary_label_->setObjectName(
		"sampling_summary_label");

	sampling_summary_label_->setWordWrap(true);
	sampling_summary_label_->setTextInteractionFlags(
		Qt::TextSelectableByMouse);

	sampling_error_label_ =
		new QLabel(summary_group_box);

	sampling_error_label_->setObjectName(
		"sampling_error_label");

	sampling_error_label_->setWordWrap(true);

	summary_layout->addWidget(
		sampling_summary_label_);

	summary_layout->addWidget(
		sampling_error_label_);

	sampling_progress_bar_ =
		new QProgressBar(content_widget);

	sampling_progress_bar_->setObjectName(
		"sampling_progress_bar");

	sampling_progress_bar_->setRange(0, 0);
	sampling_progress_bar_->setTextVisible(true);
	sampling_progress_bar_->setFormat(
		tr("正在等待抽样接口返回……"));
	sampling_progress_bar_->setVisible(false);

	generate_samples_button_ =
		new QPushButton(tr("生成样本"), content_widget);

	generate_samples_button_->setObjectName(
		"generate_samples_button");

	page_layout->addWidget(method_group_box);
	page_layout->addWidget(parameters_group_box);
	page_layout->addWidget(summary_group_box);
	page_layout->addWidget(sampling_progress_bar_);
	page_layout->addWidget(
		generate_samples_button_,
		0,
		Qt::AlignRight);
	page_layout->addStretch(1);

	sampling_design_page_index_ =
		task_tab_widget_->addTab(
			page,
			tr("抽样设计"));

	connect(
		sampling_method_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int index) {
			sampling_parameter_stack_->setCurrentIndex(
				index);
			HandleSamplingControlsChanged();
		});

	const auto connect_line_edit =
		[this](QLineEdit* line_edit) {
		connect(
			line_edit,
			&QLineEdit::textChanged,
			this,
			[this](const QString&) {
				HandleSamplingControlsChanged();
			});
		};

	connect_line_edit(sample_count_line_edit_);
	connect_line_edit(simple_random_seed_line_edit_);
	connect_line_edit(x_spacing_line_edit_);
	connect_line_edit(y_spacing_line_edit_);
	connect_line_edit(systematic_seed_line_edit_);

	connect(
		random_start_offset_check_box_,
		&QCheckBox::toggled,
		this,
		[this](bool) {
			HandleSamplingControlsChanged();
		});

	connect(
		generate_samples_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleGenerateSamples);

	RestoreSamplingDesignControls(
		task_state_.sampling_design);
}

QWidget* RemoteSamplingValidator::
CreateStratifiedSamplingPage() {
	auto* page =
		new QWidget(sampling_parameter_stack_);

	page->setObjectName(
		"stratified_sampling_page");

	page->setMinimumHeight(350);

	auto* page_layout =
		new QVBoxLayout(page);

	auto* form_layout =
		new QFormLayout();

	stratification_source_combo_box_ =
		new QComboBox(page);

	stratification_source_combo_box_->setObjectName(
		"stratification_source_combo_box");

	stratification_source_combo_box_->addItem(
		tr("按分类图类别分层"),
		static_cast<int>(
			sampling::StratificationSource::
			kClassificationMap));

	stratification_source_combo_box_->addItem(
		tr("按外部分层图层"),
		static_cast<int>(
			sampling::StratificationSource::
			kExternalLayer));

	form_layout->addRow(
		tr("分层来源："),
		stratification_source_combo_box_);

	external_stratification_widget_ =
		new QWidget(page);

	auto* external_layout =
		new QFormLayout(
			external_stratification_widget_);

	external_layout->setContentsMargins(0, 0, 0, 0);

	auto* path_widget =
		new QWidget(
			external_stratification_widget_);

	auto* path_layout =
		new QHBoxLayout(path_widget);

	path_layout->setContentsMargins(0, 0, 0, 0);

	stratification_layer_path_line_edit_ =
		new QLineEdit(path_widget);

	stratification_layer_path_line_edit_->setObjectName(
		"stratification_layer_path_line_edit");

	stratification_layer_path_line_edit_->
		setReadOnly(true);

	stratification_layer_path_line_edit_->
		setPlaceholderText(
			tr("请选择外部分层矢量图层"));

	browse_stratification_layer_button_ =
		new QPushButton(tr("浏览……"), path_widget);

	browse_stratification_layer_button_->
		setObjectName(
			"browse_stratification_layer_button");

	path_layout->addWidget(
		stratification_layer_path_line_edit_,
		1);

	path_layout->addWidget(
		browse_stratification_layer_button_);

	stratification_field_combo_box_ =
		new QComboBox(
			external_stratification_widget_);

	stratification_field_combo_box_->setObjectName(
		"stratification_field_combo_box");

	stratification_field_combo_box_->setToolTip(
		tr("字段列表必须由 B 的矢量元数据接口返回。"));

	external_layout->addRow(
		tr("外部分层图层："),
		path_widget);

	external_layout->addRow(
		tr("分层字段："),
		stratification_field_combo_box_);

	form_layout->addRow(
		external_stratification_widget_);

	stratified_sample_count_line_edit_ =
		new QLineEdit(page);

	stratified_sample_count_line_edit_->setObjectName(
		"stratified_sample_count_line_edit");

	stratified_sample_count_line_edit_->setText(
		QStringLiteral("100"));

	stratified_sample_count_line_edit_->
		setPlaceholderText(tr("例如：100"));

	allocation_method_combo_box_ =
		new QComboBox(page);

	allocation_method_combo_box_->setObjectName(
		"allocation_method_combo_box");

	allocation_method_combo_box_->addItem(
		tr("等比例分配"),
		static_cast<int>(
			sampling::AllocationMethod::
			kProportional));

	allocation_method_combo_box_->addItem(
		tr("等额分配"),
		static_cast<int>(
			sampling::AllocationMethod::kEqual));

	form_layout->addRow(
		tr("总样本数量（个）："),
		stratified_sample_count_line_edit_);

	form_layout->addRow(
		tr("分配方式："),
		allocation_method_combo_box_);

	refresh_stratum_plan_button_ =
		new QPushButton(
			tr("读取分层统计和计划"),
			page);

	refresh_stratum_plan_button_->setObjectName(
		"refresh_stratum_plan_button");

	stratum_plan_status_label_ =
		new QLabel(tr("尚未读取分层统计。"), page);

	stratum_plan_status_label_->setWordWrap(true);

	stratum_plan_table_widget_ =
		new QTableWidget(page);

	stratum_plan_table_widget_->setObjectName(
		"stratum_plan_table_widget");

	stratum_plan_table_widget_->setColumnCount(3);

	stratum_plan_table_widget_->
		setHorizontalHeaderLabels(
			QStringList()
			<< tr("分层编号")
			<< tr("统计量")
			<< tr("计划样本数"));

	stratum_plan_table_widget_->setEditTriggers(
		QAbstractItemView::NoEditTriggers);

	stratum_plan_table_widget_->
		setSelectionBehavior(
			QAbstractItemView::SelectRows);

	stratum_plan_table_widget_->
		horizontalHeader()->
		setSectionResizeMode(
			QHeaderView::Stretch);

	page_layout->addLayout(form_layout);
	page_layout->addWidget(
		refresh_stratum_plan_button_);
	page_layout->addWidget(
		stratum_plan_status_label_);
	page_layout->addWidget(
		stratum_plan_table_widget_,
		1);

	external_stratification_widget_->setVisible(
		false);

	connect(
		stratification_source_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			const auto source =
				static_cast<
				sampling::StratificationSource>(
					stratification_source_combo_box_->
					currentData().toInt());

			external_stratification_widget_->
				setVisible(
					source ==
					sampling::StratificationSource::
					kExternalLayer);

			InvalidateStratumPlan();
			HandleSamplingControlsChanged();
		});

	connect(
		browse_stratification_layer_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleBrowseStratificationLayer);

	connect(
		stratification_field_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			InvalidateStratumPlan();
			HandleSamplingControlsChanged();
		});

	connect(
		allocation_method_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			InvalidateStratumPlan();
			HandleSamplingControlsChanged();
		});

	connect(
		stratified_sample_count_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			InvalidateStratumPlan();
			HandleSamplingControlsChanged();
		});

	connect(
		refresh_stratum_plan_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleRefreshStratumPlan);

	return page;
}

QWidget* RemoteSamplingValidator::
CreateClusterSamplingPage() {
	auto* page =
		new QWidget(sampling_parameter_stack_);

	page->setObjectName(
		"cluster_sampling_page");

	page->setMinimumHeight(230);

	auto* page_layout =
		new QVBoxLayout(page);

	auto* form_layout =
		new QFormLayout();

	auto* path_widget =
		new QWidget(page);

	auto* path_layout =
		new QHBoxLayout(path_widget);

	path_layout->setContentsMargins(0, 0, 0, 0);

	cluster_layer_path_line_edit_ =
		new QLineEdit(path_widget);

	cluster_layer_path_line_edit_->setObjectName(
		"cluster_layer_path_line_edit");

	cluster_layer_path_line_edit_->setReadOnly(true);

	cluster_layer_path_line_edit_->
		setPlaceholderText(
			tr("请选择群单元矢量图层"));

	browse_cluster_layer_button_ =
		new QPushButton(tr("浏览……"), path_widget);

	browse_cluster_layer_button_->setObjectName(
		"browse_cluster_layer_button");

	path_layout->addWidget(
		cluster_layer_path_line_edit_,
		1);

	path_layout->addWidget(
		browse_cluster_layer_button_);

	cluster_id_field_combo_box_ =
		new QComboBox(page);

	cluster_id_field_combo_box_->setObjectName(
		"cluster_id_field_combo_box");

	cluster_count_line_edit_ =
		new QLineEdit(page);

	cluster_count_line_edit_->setObjectName(
		"cluster_count_line_edit");

	cluster_count_line_edit_->setText(
		QStringLiteral("1"));

	cluster_count_line_edit_->setPlaceholderText(
		tr("例如：5"));

	samples_per_cluster_line_edit_ =
		new QLineEdit(page);

	samples_per_cluster_line_edit_->setObjectName(
		"samples_per_cluster_line_edit");

	samples_per_cluster_line_edit_->setText(
		QStringLiteral("10"));

	samples_per_cluster_line_edit_->
		setPlaceholderText(
			tr("例如：10"));

	form_layout->addRow(
		tr("群单元图层："),
		path_widget);

	form_layout->addRow(
		tr("群编号字段："),
		cluster_id_field_combo_box_);

	form_layout->addRow(
		tr("抽取群数量（个）："),
		cluster_count_line_edit_);

	form_layout->addRow(
		tr("每群样本数（个）："),
		samples_per_cluster_line_edit_);

	refresh_cluster_info_button_ =
		new QPushButton(
			tr("读取可用群数量"),
			page);

	refresh_cluster_info_button_->setObjectName(
		"refresh_cluster_info_button");

	available_cluster_count_label_ =
		new QLabel(
			tr("可用群数量：尚未读取"),
			page);

	available_cluster_count_label_->setObjectName(
		"available_cluster_count_label");

	page_layout->addLayout(form_layout);
	page_layout->addWidget(
		refresh_cluster_info_button_);
	page_layout->addWidget(
		available_cluster_count_label_);
	page_layout->addStretch(1);

	connect(
		browse_cluster_layer_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleBrowseClusterLayer);

	connect(
		cluster_id_field_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			InvalidateClusterInfo();
			HandleSamplingControlsChanged();
		});

	connect(
		cluster_count_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			HandleSamplingControlsChanged();
		});

	connect(
		samples_per_cluster_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			HandleSamplingControlsChanged();
		});

	connect(
		refresh_cluster_info_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleRefreshClusterInfo);

	return page;
}

void RemoteSamplingValidator::
HandleSamplingControlsChanged() {
	if (is_restoring_sampling_controls_) {
		return;
	}

	CaptureSamplingDesignState();
	MarkDirty();
	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
CaptureSamplingDesignState() {
	if (sampling_method_combo_box_ == nullptr) {
		return;
	}

	SamplingDesignState& state =
		task_state_.sampling_design;

	state.method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	state.simple_random_sample_count =
		sample_count_line_edit_->text();

	state.simple_random_seed =
		simple_random_seed_line_edit_->text();

	state.systematic_x_spacing =
		x_spacing_line_edit_->text();

	state.systematic_y_spacing =
		y_spacing_line_edit_->text();

	state.systematic_random_start =
		random_start_offset_check_box_->isChecked();

	state.systematic_seed =
		systematic_seed_line_edit_->text();

	state.stratification_source =
		static_cast<
		sampling::StratificationSource>(
			stratification_source_combo_box_->
			currentData().toInt());

	state.stratification_layer_path =
		stratification_layer_path_line_edit_->text();

	state.stratification_field =
		stratification_field_combo_box_->
		currentText().trimmed();

	state.allocation_method =
		static_cast<sampling::AllocationMethod>(
			allocation_method_combo_box_->
			currentData().toInt());

	state.stratified_sample_count =
		stratified_sample_count_line_edit_->text();

	state.cluster_layer_path =
		cluster_layer_path_line_edit_->text();

	state.cluster_id_field =
		cluster_id_field_combo_box_->
		currentText().trimmed();

	state.cluster_count =
		cluster_count_line_edit_->text();

	state.samples_per_cluster =
		samples_per_cluster_line_edit_->text();
}

void RemoteSamplingValidator::
RestoreSamplingDesignControls(
	const SamplingDesignState& state) {
	if (sampling_method_combo_box_ == nullptr) {
		return;
	}

	is_restoring_sampling_controls_ = true;

	const int method_index =
		sampling_method_combo_box_->findData(
			static_cast<int>(state.method));

	sampling_method_combo_box_->setCurrentIndex(
		method_index >= 0 ? method_index : 0);

	sample_count_line_edit_->setText(
		state.simple_random_sample_count);

	simple_random_seed_line_edit_->setText(
		state.simple_random_seed);

	x_spacing_line_edit_->setText(
		state.systematic_x_spacing);

	y_spacing_line_edit_->setText(
		state.systematic_y_spacing);

	random_start_offset_check_box_->setChecked(
		state.systematic_random_start);

	systematic_seed_line_edit_->setText(
		state.systematic_seed);

	const int source_index =
		stratification_source_combo_box_->findData(
			static_cast<int>(
				state.stratification_source));

	stratification_source_combo_box_->
		setCurrentIndex(
			source_index >= 0 ? source_index : 0);

	stratification_layer_path_line_edit_->setText(
		state.stratification_layer_path);

	PopulateFieldComboBox(
		stratification_field_combo_box_,
		QStringList(),
		state.stratification_field);

	const int allocation_index =
		allocation_method_combo_box_->findData(
			static_cast<int>(
				state.allocation_method));

	allocation_method_combo_box_->setCurrentIndex(
		allocation_index >= 0
		? allocation_index
		: 0);

	stratified_sample_count_line_edit_->setText(
		state.stratified_sample_count);

	cluster_layer_path_line_edit_->setText(
		state.cluster_layer_path);

	PopulateFieldComboBox(
		cluster_id_field_combo_box_,
		QStringList(),
		state.cluster_id_field);

	cluster_count_line_edit_->setText(
		state.cluster_count);

	samples_per_cluster_line_edit_->setText(
		state.samples_per_cluster);

	sampling_parameter_stack_->setCurrentIndex(
		sampling_method_combo_box_->
		currentIndex());

	external_stratification_widget_->setVisible(
		state.stratification_source ==
		sampling::StratificationSource::
		kExternalLayer);

	is_restoring_sampling_controls_ = false;

	InvalidateStratumPlan();
	InvalidateClusterInfo();
	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
PopulateFieldComboBox(
	QComboBox* combo_box,
	const QStringList& fields,
	const QString& preferred_field) {
	if (combo_box == nullptr) {
		return;
	}

	QSignalBlocker blocker(combo_box);

	combo_box->clear();
	combo_box->addItems(fields);

	const QString saved_field =
		preferred_field.trimmed();

	if (!saved_field.isEmpty() &&
		combo_box->findText(saved_field) < 0) {
		combo_box->addItem(saved_field);
	}

	const int preferred_index =
		combo_box->findText(saved_field);

	if (preferred_index >= 0) {
		combo_box->setCurrentIndex(
			preferred_index);
	}
	else {
		combo_box->setCurrentIndex(-1);
	}
}

void RemoteSamplingValidator::
InvalidateStratumPlan() {
	stratum_plan_valid_ = false;
	stratum_plan_.clear();

	if (stratum_plan_table_widget_ != nullptr) {
		stratum_plan_table_widget_->
			setRowCount(0);
	}

	if (stratum_plan_status_label_ != nullptr) {
		stratum_plan_status_label_->setText(
			tr("参数已变化，请重新读取分层统计。"));
	}
}

void RemoteSamplingValidator::
InvalidateClusterInfo() {
	cluster_info_valid_ = false;
	available_cluster_count_ = -1;

	if (available_cluster_count_label_ != nullptr) {
		available_cluster_count_label_->setText(
			tr("可用群数量：尚未读取"));
	}
}
void RemoteSamplingValidator::
HandleBrowseStratificationLayer() {
	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择外部分层图层"),
			QString(),
			tr("矢量文件 "
				"(*.shp *.geojson *.json *.gpkg);;"
				"所有文件 (*.*)"));

	if (file_path.isEmpty()) {
		return;
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	stratification_layer_path_line_edit_->
		setText(absolute_path);

	InvalidateStratumPlan();

	QStringList fields;

	const sampling::OperationResult result =
		RequestVectorFieldsFromStudentB(
			absolute_path,
			&fields);

	if (!result.ok) {
		PopulateFieldComboBox(
			stratification_field_combo_box_,
			QStringList(),
			QString());

		QMessageBox::critical(
			this,
			tr("无法读取分层字段"),
			tr("无法读取外部分层图层字段：\n%1\n\n原因：%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		AppendLog(
			tr("[分层统计][错误] 读取字段失败；"
				"路径=%1；原因=%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		HandleSamplingControlsChanged();
		return;
	}

	const QString preferred_field =
		task_state_.sampling_design
		.stratification_field;

	PopulateFieldComboBox(
		stratification_field_combo_box_,
		fields,
		fields.contains(preferred_field)
		? preferred_field
		: QString());

	HandleSamplingControlsChanged();
}

void RemoteSamplingValidator::
HandleBrowseClusterLayer() {
	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择群单元图层"),
			QString(),
			tr("矢量文件 "
				"(*.shp *.geojson *.json *.gpkg);;"
				"所有文件 (*.*)"));

	if (file_path.isEmpty()) {
		return;
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	cluster_layer_path_line_edit_->
		setText(absolute_path);

	InvalidateClusterInfo();

	QStringList fields;

	const sampling::OperationResult result =
		RequestVectorFieldsFromStudentB(
			absolute_path,
			&fields);

	if (!result.ok) {
		PopulateFieldComboBox(
			cluster_id_field_combo_box_,
			QStringList(),
			QString());

		QMessageBox::critical(
			this,
			tr("无法读取群编号字段"),
			tr("无法读取群单元图层字段：\n%1\n\n原因：%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		AppendLog(
			tr("[整群统计][错误] 读取字段失败；"
				"路径=%1；原因=%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		HandleSamplingControlsChanged();
		return;
	}

	const QString preferred_field =
		task_state_.sampling_design
		.cluster_id_field;

	PopulateFieldComboBox(
		cluster_id_field_combo_box_,
		fields,
		fields.contains(preferred_field)
		? preferred_field
		: QString());

	HandleSamplingControlsChanged();
}
void RemoteSamplingValidator::
HandleRefreshStratumPlan() {
	sampling::SamplingParameters parameters;
	QStringList errors;

	if (!ValidateSamplingParameters(
		&parameters,
		&errors,
		false)) {
		QMessageBox::warning(
			this,
			tr("无法读取分层统计"),
			errors.join(QStringLiteral("\n")));
		return;
	}

	// 新一次读取开始前，旧计划立即失效。
	// 如果 B 失败，不能继续使用旧计划生成。
	InvalidateStratumPlan();

	QVector<sampling::StratumPlanRow>
		next_plan;

	SetSamplingBusy(true);

	const sampling::OperationResult result =
		RequestStratumPlanFromStudentB(
			parameters,
			&next_plan);

	SetSamplingBusy(false);

	if (!result.ok) {
		QMessageBox::critical(
			this,
			tr("读取分层统计失败"),
			result.message);

		AppendLog(
			tr("[分层统计][错误] %1")
			.arg(result.message));

		return;
	}

	// 不重新计算或修改 B 返回的计划。
	stratum_plan_ = std::move(next_plan);
	stratum_plan_valid_ = true;

	stratum_plan_table_widget_->clearContents();
	stratum_plan_table_widget_->setRowCount(
		stratum_plan_.size());

	for (int row = 0;
		row < stratum_plan_.size();
		++row) {
		const sampling::StratumPlanRow&
			plan_row = stratum_plan_.at(row);

		stratum_plan_table_widget_->setItem(
			row,
			0,
			new QTableWidgetItem(
				plan_row.stratum_id));

		stratum_plan_table_widget_->setItem(
			row,
			1,
			new QTableWidgetItem(
				plan_row.statistic));

		stratum_plan_table_widget_->setItem(
			row,
			2,
			new QTableWidgetItem(
				QString::number(
					plan_row
					.planned_sample_count)));
	}

	stratum_plan_status_label_->setText(
		tr("已读取 %1 个分层；表中数值完全来自 B。")
		.arg(stratum_plan_.size()));

	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
HandleRefreshClusterInfo() {
	sampling::SamplingParameters parameters;
	QStringList errors;

	if (!ValidateSamplingParameters(
		&parameters,
		&errors,
		false)) {
		QMessageBox::warning(
			this,
			tr("无法读取可用群数量"),
			errors.join(QStringLiteral("\n")));
		return;
	}

	// 新一次读取开始前，旧群数量立即失效。
	InvalidateClusterInfo();

	int next_available_count = -1;

	SetSamplingBusy(true);

	const sampling::OperationResult result =
		RequestAvailableClusterCountFromStudentB(
			parameters.cluster_layer_path,
			parameters.cluster_id_field,
			&next_available_count);

	SetSamplingBusy(false);

	if (!result.ok) {
		QMessageBox::critical(
			this,
			tr("读取可用群数量失败"),
			result.message);

		AppendLog(
			tr("[整群统计][错误] %1")
			.arg(result.message));

		return;
	}

	if (next_available_count < 0) {
		QMessageBox::critical(
			this,
			tr("读取可用群数量失败"),
			tr("B 返回了负数群数量。"));
		return;
	}

	available_cluster_count_ =
		next_available_count;

	cluster_info_valid_ = true;

	available_cluster_count_label_->setText(
		tr("可用群数量：%1")
		.arg(available_cluster_count_));

	RefreshSamplingDesign();
}
bool RemoteSamplingValidator::
ValidateSamplingParameters(
	sampling::SamplingParameters* parameters,
	QStringList* errors,
	bool require_preview,
	bool require_current_study_area) const {
	if (parameters == nullptr ||
		errors == nullptr) {
		return false;
	}

	*parameters = sampling::SamplingParameters();
	errors->clear();

	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		errors->append(
			tr("尚未加载有效分类图。"));
	}

	if (require_current_study_area &&
		(vector_reader_ == nullptr ||
			!vector_reader_->IsOpen())) {
		errors->append(
			tr("尚未加载有效研究区。"));
	}

	if (sampling_method_combo_box_ == nullptr) {
		errors->append(
			tr("抽样方法控件尚未初始化。"));
		return false;
	}

	const auto method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	static const QRegularExpression
		kSignedIntegerExpression(
			QRegularExpression::anchoredPattern(
				QStringLiteral("[+-]?\\d+")));

	static const QRegularExpression
		kUnsignedIntegerExpression(
			QRegularExpression::anchoredPattern(
				QStringLiteral("\\d+")));

	static const QRegularExpression
		kRealNumberExpression(
			QRegularExpression::anchoredPattern(
				QStringLiteral(
					"[+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+)"
					"(?:[eE][+-]?\\d+)?")));

	const auto parse_positive_integer =
		[this, errors](
			const QString& label,
			const QString& input,
			int* output) {
				const QString text = input.trimmed();

				if (text.isEmpty()) {
					errors->append(
						tr("%1不能为空。").arg(label));
					return;
				}

				bool ok = false;

				const qlonglong value =
					text.toLongLong(&ok, 10);

				if (!ok) {
					errors->append(
						kSignedIntegerExpression
						.match(text).hasMatch()
						? tr("%1发生整数溢出。")
						.arg(label)
						: tr("%1必须是整数，"
							"不能包含字母或小数。")
						.arg(label));
					return;
				}

				if (value <= 0) {
					errors->append(
						tr("%1必须大于 0。")
						.arg(label));
					return;
				}

				if (value >
					std::numeric_limits<int>::max()) {
					errors->append(
						tr("%1发生整数溢出，"
							"最大值为 2147483647。")
						.arg(label));
					return;
				}

				*output = static_cast<int>(value);
		};

	const auto parse_seed =
		[this, errors](
			const QString& label,
			const QString& input,
			quint32* output) {
				const QString text = input.trimmed();

				if (text.isEmpty()) {
					errors->append(
						tr("%1不能为空。").arg(label));
					return;
				}

				if (!kUnsignedIntegerExpression
					.match(text).hasMatch()) {
					errors->append(
						tr("%1必须是 0～4294967295 "
							"之间的整数。").arg(label));
					return;
				}

				bool ok = false;
				const qulonglong value =
					text.toULongLong(&ok, 10);

				if (!ok ||
					value >
					static_cast<qulonglong>(
						std::numeric_limits<
						quint32>::max())) {
					errors->append(
						tr("%1发生无符号整数溢出，"
							"最大值为 4294967295。")
						.arg(label));
					return;
				}

				*output = static_cast<quint32>(value);
		};

	const auto parse_spacing =
		[this, errors](
			const QString& label,
			const QString& input,
			double* output) {
				const QString text = input.trimmed();

				if (text.isEmpty()) {
					errors->append(
						tr("%1不能为空。").arg(label));
					return;
				}

				if (!kRealNumberExpression
					.match(text).hasMatch()) {
					errors->append(
						tr("%1必须是数字。").arg(label));
					return;
				}

				bool ok = false;
				const double value =
					text.toDouble(&ok);

				if (!ok || !std::isfinite(value)) {
					errors->append(
						tr("%1发生数值溢出。").arg(label));
					return;
				}

				if (value <= 0.0) {
					errors->append(
						tr("%1必须大于 0。").arg(label));
					return;
				}

				*output = value;
		};

	if (method ==
		sampling::SamplingMethod::kSimpleRandom) {
		parse_positive_integer(
			tr("样本数量"),
			sample_count_line_edit_->text(),
			&parameters->sample_count);

		parse_seed(
			tr("简单随机抽样的随机种子"),
			simple_random_seed_line_edit_->text(),
			&parameters->random_seed);
	}
	else if (
		method ==
		sampling::SamplingMethod::kSystematic) {
		parse_spacing(
			tr("X 间距"),
			x_spacing_line_edit_->text(),
			&parameters->x_spacing);

		parse_spacing(
			tr("Y 间距"),
			y_spacing_line_edit_->text(),
			&parameters->y_spacing);

		parameters->use_random_start_offset =
			random_start_offset_check_box_->
			isChecked();

		parse_seed(
			tr("系统抽样的随机种子"),
			systematic_seed_line_edit_->text(),
			&parameters->random_seed);
	}
	else if (
		method ==
		sampling::SamplingMethod::kStratified) {
		parameters->stratification_source =
			static_cast<
			sampling::StratificationSource>(
				stratification_source_combo_box_->
				currentData().toInt());

		parameters->allocation_method =
			static_cast<sampling::AllocationMethod>(
				allocation_method_combo_box_->
				currentData().toInt());

		parameters->stratification_layer_path =
			stratification_layer_path_line_edit_->
			text().trimmed();

		parameters->stratification_field =
			stratification_field_combo_box_->
			currentText().trimmed();

		parse_positive_integer(
			tr("分层抽样总样本数量"),
			stratified_sample_count_line_edit_->
			text(),
			&parameters->sample_count);

		if (parameters->stratification_source ==
			sampling::StratificationSource::
			kExternalLayer) {
			if (parameters->
				stratification_layer_path
				.isEmpty()) {
				errors->append(
					tr("尚未选择外部分层图层。"));
			}

			if (parameters->
				stratification_field
				.isEmpty()) {
				errors->append(
					tr("尚未选择分层字段。"));
			}
		}

		if (require_preview &&
			!stratum_plan_valid_) {
			errors->append(
				tr("尚未读取当前参数对应的"
					"分层统计和计划。"));
		}
	}
	else if (
		method ==
		sampling::SamplingMethod::kCluster) {
		parameters->cluster_layer_path =
			cluster_layer_path_line_edit_->
			text().trimmed();

		parameters->cluster_id_field =
			cluster_id_field_combo_box_->
			currentText().trimmed();

		parse_positive_integer(
			tr("抽取群数量"),
			cluster_count_line_edit_->text(),
			&parameters->cluster_count);

		parse_positive_integer(
			tr("每群样本数"),
			samples_per_cluster_line_edit_->text(),
			&parameters->samples_per_cluster);

		if (parameters->
			cluster_layer_path
			.isEmpty()) {
			errors->append(
				tr("尚未选择群单元图层。"));
		}

		if (parameters->
			cluster_id_field
			.isEmpty()) {
			errors->append(
				tr("尚未选择群编号字段，"
					"或所选字段不存在。"));
		}

		if (require_preview &&
			!cluster_info_valid_) {
			errors->append(
				tr("尚未读取当前群字段的"
					"可用群数量。"));
		}

		if (cluster_info_valid_ &&
			parameters->cluster_count >
			available_cluster_count_) {
			errors->append(
				tr("抽取群数量 %1 超过可用群数量 %2。")
				.arg(parameters->cluster_count)
				.arg(available_cluster_count_));
		}
	}
	else {
		errors->append(
			tr("所选抽样方法无效。"));
	}

	return errors->isEmpty();
}

void RemoteSamplingValidator::
RefreshSamplingDesign() {
	if (sampling_method_combo_box_ == nullptr ||
		sampling_parameter_stack_ == nullptr ||
		sampling_summary_label_ == nullptr ||
		sampling_error_label_ == nullptr ||
		generate_samples_button_ == nullptr) {
		return;
	}

	const auto method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	sampling_parameter_stack_->setCurrentIndex(
		sampling_method_combo_box_->
		currentIndex());

	sampling::SamplingParameters parameters;
	QStringList errors;

	const bool is_valid =
		ValidateSamplingParameters(
			&parameters,
			&errors);

	QString summary;

	if (method ==
		sampling::SamplingMethod::kSimpleRandom) {
		summary =
			tr("方法：简单随机抽样\n"
				"样本数量：%1 个\n"
				"随机种子：%2")
			.arg(sample_count_line_edit_->text())
			.arg(simple_random_seed_line_edit_->
				text());
	}
	else if (
		method ==
		sampling::SamplingMethod::kSystematic) {
		summary =
			tr("方法：系统抽样\n"
				"X 间距：%1（分类图坐标单位）\n"
				"Y 间距：%2（分类图坐标单位）\n"
				"随机起点偏移：%3\n"
				"随机种子：%4")
			.arg(x_spacing_line_edit_->text())
			.arg(y_spacing_line_edit_->text())
			.arg(random_start_offset_check_box_->
				isChecked()
				? tr("是")
				: tr("否"))
			.arg(systematic_seed_line_edit_->
				text());
	}
	else if (
		method ==
		sampling::SamplingMethod::kStratified) {
		const auto source =
			static_cast<
			sampling::StratificationSource>(
				stratification_source_combo_box_->
				currentData().toInt());

		summary =
			tr("方法：分层随机抽样\n"
				"分层来源：%1\n"
				"外部分层图层：%2\n"
				"分层字段：%3\n"
				"总样本数：%4\n"
				"分配方式：%5\n"
				"分层计划状态：%6")
			.arg(
				source ==
				sampling::StratificationSource::
				kClassificationMap
				? tr("分类图类别")
				: tr("外部分层图层"))
			.arg(
				source ==
				sampling::StratificationSource::
				kClassificationMap
				? tr("不适用")
				: stratification_layer_path_line_edit_->
				text())
			.arg(
				source ==
				sampling::StratificationSource::
				kClassificationMap
				? tr("分类值")
				: stratification_field_combo_box_->
				currentText())
			.arg(
				stratified_sample_count_line_edit_->
				text())
			.arg(
				allocation_method_combo_box_->
				currentData().toInt() ==
				static_cast<int>(
					sampling::AllocationMethod::
					kProportional)
				? tr("等比例")
				: tr("等额"))
			.arg(
				stratum_plan_valid_
				? tr("已读取，共 %1 层")
				.arg(stratum_plan_.size())
				: tr("未读取或已失效"));
	}
	else {
		summary =
			tr("方法：整群抽样\n"
				"群单元图层：%1\n"
				"群编号字段：%2\n"
				"抽取群数量：%3\n"
				"每群样本数：%4\n"
				"可用群数量：%5")
			.arg(cluster_layer_path_line_edit_->
				text())
			.arg(cluster_id_field_combo_box_->
				currentText())
			.arg(cluster_count_line_edit_->text())
			.arg(samples_per_cluster_line_edit_->
				text())
			.arg(
				cluster_info_valid_
				? QString::number(
					available_cluster_count_)
				: tr("尚未读取"));
	}

	sampling_summary_label_->setText(summary);

	if (is_valid) {
		sampling_error_label_->setText(
			tr("参数有效，可以生成样本。"));

		sampling_error_label_->setStyleSheet(
			"QLabel { color: #1b7f3a; }");
	}
	else {
		sampling_error_label_->setText(
			tr("请修正：\n• %1")
			.arg(errors.join(
				QStringLiteral("\n• "))));

		sampling_error_label_->setStyleSheet(
			"QLabel { color: #b00020; }");
	}

	generate_samples_button_->setEnabled(
		is_valid &&
		!is_sampling_busy_ &&
		!is_batch_running_);
}

void RemoteSamplingValidator::
SetSamplingBusy(bool busy) {
	if (is_sampling_busy_ == busy) {
		return;
	}

	is_sampling_busy_ = busy;

	sampling_method_combo_box_->setEnabled(!busy);
	sampling_parameter_stack_->setEnabled(!busy);
	sampling_progress_bar_->setVisible(busy);

	if (busy) {
		QApplication::setOverrideCursor(
			Qt::WaitCursor);
	}
	else if (
		QApplication::overrideCursor() != nullptr) {
		QApplication::restoreOverrideCursor();
	}

	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
HandleGenerateSamples() {
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("批处理期间不能执行单次样本生成，"
				"请等待批处理队列结束。"));

		return;
	}

	if (is_sampling_busy_) {
		return;
	}

	sampling::SamplingParameters parameters;
	QStringList errors;

	if (!ValidateSamplingParameters(
		&parameters,
		&errors)) {
		RefreshSamplingDesign();

		QMessageBox::warning(
			this,
			tr("无法生成样本"),
			errors.join(QStringLiteral("\n")));

		return;
	}

	if (!MaybeResolveUnsavedReview()) {
		return;
	}

	if (!task_state_.samples.isEmpty() ||
		!task_state_.review_records.isEmpty()) {
		const QMessageBox::StandardButton answer =
			QMessageBox::question(
				this,
				tr("替换已有样本"),
				tr("当前工程已有 %1 个样本和 %2 条确认记录。\n\n"
					"只有 B 成功返回新样本后，旧样本和确认记录"
					"才会被清除；取消或生成失败不会改变现有结果。"
					"\n\n是否继续？")
				.arg(task_state_.samples.size())
				.arg(task_state_.review_records.size()),
				QMessageBox::Yes |
				QMessageBox::No,
				QMessageBox::No);

		if (answer != QMessageBox::Yes) {
			return;
		}
	}

	const auto method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	// 只能向临时容器写入。B 失败时绝不能动 task_state_。
	QVector<sampling::Sample> next_samples;

	SetSamplingBusy(true);

	statusBar()->showMessage(
		tr("正在生成样本……"));

	QCoreApplication::processEvents(
		QEventLoop::ExcludeUserInputEvents);

	const sampling::OperationResult result =
		RequestSamplesFromStudentB(
			method,
			parameters,
			&next_samples);

	SetSamplingBusy(false);

	if (!result.ok) {
		// 对话框正文直接显示 B 的原始错误信息。
		QMessageBox::critical(
			this,
			tr("样本生成失败"),
			result.message);

		AppendLog(
			tr("[抽样][错误] %1")
			.arg(result.message));

		statusBar()->showMessage(
			tr("样本生成失败"),
			5000);

		return;
	}

	QString sample_validation_error;

	if (!ValidateGeneratedSamples(
		method,
		next_samples,
		&sample_validation_error)) {
		const QString message =
			tr("同学 B 返回的样本数据无效：\n%1")
			.arg(sample_validation_error);

		QMessageBox::critical(
			this,
			tr("样本数据无效"),
			message);

		AppendLog(
			tr("[抽样][接口校验失败] %1")
			.arg(sample_validation_error));

		statusBar()->showMessage(
			tr("样本生成失败：返回数据无效"),
			5000);

		return;
	}

	// 明确记录本次实际成功生成样本的方法。
	task_state_.sampling_design.method =
		method;

	// 从这里开始才提交新状态。
	task_state_.sample_path.clear();
	task_state_.samples =
		std::move(next_samples);

	// 新样本与旧确认记录没有对应关系。
	task_state_.review_records.clear();

	ClearAccuracyReport(
		tr("样本已重新生成，"
			"请完成确认后重新生成精度报告。"));

	selected_sample_index_ = 0;
	review_form_dirty_ = false;

	// 该函数一次完成地图、图层节点、表格和统计刷新。
	RefreshSampleViews();

	if (sample_points_layer_item_ != nullptr) {
		layer_tree_widget_->setCurrentItem(
			sample_points_layer_item_);
	}

	MarkDirty();

	AppendLog(
		tr("[抽样] 生成成功；方法=%1；样本总数=%2")
		.arg(
			sampling::SamplingMethodToString(
				method))
		.arg(task_state_.samples.size()));

	statusBar()->showMessage(
		tr("样本生成成功，共 %1 个")
		.arg(task_state_.samples.size()),
		5000);

	if (sample_confirmation_page_index_ >= 0) {
		task_tab_widget_->setCurrentIndex(
			sample_confirmation_page_index_);
	}
}

sampling::OperationResult RemoteSamplingValidator::
RequestVectorFieldsFromStudentB(
	const QString& file_path,
	QStringList* fields) const {
	return sampling::VectorReader::ReadFieldNames(
		file_path,
		fields);
}

sampling::OperationResult RemoteSamplingValidator::
RequestStratumPlanFromStudentB(
	const sampling::SamplingParameters& parameters,
	QVector<sampling::StratumPlanRow>* plan) const {
	return sampling::SamplingFactory::BuildStratumPlan(
		raster_reader_.get(),
		vector_reader_.get(),
		parameters,
		plan);
}

sampling::OperationResult RemoteSamplingValidator::
RequestAvailableClusterCountFromStudentB(
	const QString& file_path,
	const QString& field_name,
	int* available_cluster_count) const {
	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		return sampling::OperationResult::Fail(
			tr("请先成功加载分类图。"));
	}

	return sampling::SamplingFactory::
		CountAvailableClusters(
			file_path,
			field_name,
			raster_reader_->info().projection_wkt,
			vector_reader_.get(),
			available_cluster_count);
}

sampling::OperationResult RemoteSamplingValidator::
RequestSamplesFromStudentB(
	sampling::SamplingMethod method,
	const sampling::SamplingParameters& parameters,
	QVector<sampling::Sample>* samples) const {
	return sampling::SamplingFactory::Generate(
		method,
		raster_reader_.get(),
		vector_reader_.get(),
		parameters,
		samples,
		method == sampling::SamplingMethod::kStratified
			? &stratum_plan_
			: nullptr);
}

void RemoteSamplingValidator::
CreateSampleConfirmationPage() {
	auto* page =
		new QWidget(task_tab_widget_);

	page->setObjectName(
		"sample_confirmation_page");

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(
		12, 12, 12, 12);

	page_layout->setSpacing(8);

	sample_statistics_label_ =
		new QLabel(
			tr("样本总数：0　已确认：0　待确认：0"),
			page);

	sample_table_widget_ =
		new QTableWidget(page);

	sample_table_widget_->setObjectName(
		"sample_table_widget");

	sample_table_widget_->setColumnCount(10);

	sample_table_widget_->setHorizontalHeaderLabels(
		QStringList()
		<< tr("编号")
		<< tr("X")
		<< tr("Y")
		<< tr("抽样方法")
		<< tr("分层编号")
		<< tr("群编号")
		<< tr("原分类")
		<< tr("人工类别")
		<< tr("确认状态")
		<< tr("质量等级"));

	sample_table_widget_->setSelectionBehavior(
		QAbstractItemView::SelectRows);

	sample_table_widget_->setSelectionMode(
		QAbstractItemView::SingleSelection);

	sample_table_widget_->setEditTriggers(
		QAbstractItemView::NoEditTriggers);

	sample_table_widget_->setSortingEnabled(false);
	sample_table_widget_->setAlternatingRowColors(true);
	sample_table_widget_->setMinimumHeight(260);
	sample_table_widget_->horizontalHeader()->
		setSectionResizeMode(
			QHeaderView::ResizeToContents);

	sample_table_widget_->horizontalHeader()->
		setStretchLastSection(true);

	auto* details_group_box =
		new QGroupBox(
			tr("当前样本"),
			page);

	auto* details_layout =
		new QFormLayout(details_group_box);

	selected_sample_id_label_ =
		new QLabel(tr("未选择"), details_group_box);

	selected_coordinate_label_ =
		new QLabel(tr("-"), details_group_box);

	selected_method_label_ =
		new QLabel(tr("-"), details_group_box);

	selected_classified_label_ =
		new QLabel(tr("-"), details_group_box);

	details_layout->addRow(
		tr("编号："),
		selected_sample_id_label_);

	details_layout->addRow(
		tr("坐标："),
		selected_coordinate_label_);

	details_layout->addRow(
		tr("抽样方法："),
		selected_method_label_);

	details_layout->addRow(
		tr("classified_label："),
		selected_classified_label_);

	auto* review_group_box =
		new QGroupBox(
			tr("人工确认"),
			page);

	auto* review_layout =
		new QFormLayout(review_group_box);

	ground_truth_label_line_edit_ =
		new QLineEdit(review_group_box);

	ground_truth_label_line_edit_->setValidator(
		new QIntValidator(
			0,
			std::numeric_limits<int>::max(),
			ground_truth_label_line_edit_));

	review_status_combo_box_ =
		new QComboBox(review_group_box);

	review_status_combo_box_->addItem(
		tr("Pending"),
		static_cast<int>(
			sampling::ReviewStatus::kPending));

	review_status_combo_box_->addItem(
		tr("Accepted"),
		static_cast<int>(
			sampling::ReviewStatus::kAccepted));

	review_status_combo_box_->addItem(
		tr("Rejected"),
		static_cast<int>(
			sampling::ReviewStatus::kRejected));

	review_status_combo_box_->addItem(
		tr("Uncertain"),
		static_cast<int>(
			sampling::ReviewStatus::kUncertain));

	quality_score_label_ =
		new QLabel(
			tr("60"),
			review_group_box);

	confidence_combo_box_ =
		new QComboBox(review_group_box);

	confidence_combo_box_->addItem(
		tr("一般或未指定"),
		false);

	confidence_combo_box_->addItem(
		tr("非常确定（+20）"),
		true);

	image_condition_combo_box_ =
		new QComboBox(review_group_box);

	image_condition_combo_box_->addItem(
		tr("一般或不清晰"),
		false);

	image_condition_combo_box_->addItem(
		tr("参考影像清晰（+10）"),
		true);

	location_condition_combo_box_ =
		new QComboBox(review_group_box);

	location_condition_combo_box_->addItem(
		tr("普通位置"),
		kQualityLocationOrdinary);

	location_condition_combo_box_->addItem(
		tr("纯净地物内部（+10）"),
		kQualityLocationPure);

	location_condition_combo_box_->addItem(
		tr("边界或混合像元（-20）"),
		kQualityLocationBoundaryOrMixed);

	consistent_evidence_check_box_ =
		new QCheckBox(
			tr("多源证据一致（+10）"),
			review_group_box);

	severe_issue_check_box_ =
		new QCheckBox(
			tr("严重问题或样本不可用（-30）"),
			review_group_box);

	calculate_quality_button_ =
		new QPushButton(
			tr("自动计算质量"),
			review_group_box);

	quality_level_combo_box_ =
		new QComboBox(review_group_box);

	const QVector<sampling::QualityLevel>
		quality_levels = {
			sampling::QualityLevel::kA,
			sampling::QualityLevel::kB,
			sampling::QualityLevel::kC,
			sampling::QualityLevel::kD,
			sampling::QualityLevel::kE,
	};

	for (sampling::QualityLevel quality_level :
	quality_levels) {
		quality_level_combo_box_->addItem(
			sampling::QualityLevelToString(
				quality_level),
			static_cast<int>(quality_level));
	}

	quality_level_help_label_ =
		new QLabel(
			tr(
				"A（90–100）：非常可靠，优先保留。\n"
				"B（75–89）：比较可靠，可正常使用。\n"
				"C（60–74）：一般可靠，建议复核。\n"
				"D（40–59）：不太可靠，不建议直接用于正式评价。\n"
				"E（0–39）：不可用，应从精度评价中排除。"),
			review_group_box);

	quality_level_help_label_->setWordWrap(true);

	quality_level_help_label_->setStyleSheet(
		"QLabel { color: #555555; "
		"background: #f5f5f5; padding: 6px; }");

	reviewer_line_edit_ =
		new QLineEdit(review_group_box);

	review_note_text_edit_ =
		new QPlainTextEdit(review_group_box);

	review_note_text_edit_->setMaximumHeight(90);

	review_layout->addRow(
		tr("ground_truth_label："),
		ground_truth_label_line_edit_);

	review_layout->addRow(
		tr("review_status："),
		review_status_combo_box_);

	review_layout->addRow(
		tr("quality_score："),
		quality_score_label_);

	review_layout->addRow(
		tr("人工置信度："),
		confidence_combo_box_);

	review_layout->addRow(
		tr("参考影像条件："),
		image_condition_combo_box_);

	review_layout->addRow(
		tr("样本位置条件："),
		location_condition_combo_box_);

	review_layout->addRow(
		consistent_evidence_check_box_);

	review_layout->addRow(
		severe_issue_check_box_);

	review_layout->addRow(
		calculate_quality_button_);

	review_layout->addRow(
		tr("quality_level："),
		quality_level_combo_box_);

	review_layout->addRow(
		quality_level_help_label_);

	review_layout->addRow(
		tr("reviewer："),
		reviewer_line_edit_);

	review_layout->addRow(
		tr("note："),
		review_note_text_edit_);

	auto* review_history_group_box =
		new QGroupBox(
			tr("确认历史"),
			page);

	auto* review_history_layout =
		new QVBoxLayout(
			review_history_group_box);

	review_history_table_widget_ =
		new QTableWidget(
			review_history_group_box);

	review_history_table_widget_->setColumnCount(8);

	review_history_table_widget_->
		setHorizontalHeaderLabels(
			QStringList()
			<< tr("样本编号")
			<< tr("旧类别")
			<< tr("新类别")
			<< tr("状态")
			<< tr("质量等级")
			<< tr("确认人")
			<< tr("时间")
			<< tr("备注"));

	review_history_table_widget_->
		setEditTriggers(
			QAbstractItemView::NoEditTriggers);

	review_history_table_widget_->
		setSelectionBehavior(
			QAbstractItemView::SelectRows);

	review_history_table_widget_->
		setSelectionMode(
			QAbstractItemView::NoSelection);

	review_history_table_widget_->
		setAlternatingRowColors(true);

	review_history_table_widget_->
		verticalHeader()->setVisible(false);

	review_history_table_widget_->
		horizontalHeader()->setSectionResizeMode(
			QHeaderView::ResizeToContents);

	review_history_table_widget_->
		horizontalHeader()->setStretchLastSection(
			true);

	review_history_table_widget_->
		setMinimumHeight(180);

	review_history_layout->addWidget(
		review_history_table_widget_);

	sample_value_error_label_ =
		new QLabel(page);

	sample_value_error_label_->setWordWrap(true);

	sample_value_error_label_->setStyleSheet(
		"QLabel { color: #b00020; }");

	auto* button_layout =
		new QHBoxLayout();

	previous_sample_button_ =
		new QPushButton(tr("上一条"), page);

	next_sample_button_ =
		new QPushButton(tr("下一条"), page);

	save_review_button_ =
		new QPushButton(tr("保存确认"), page);

	button_layout->addWidget(
		previous_sample_button_);

	button_layout->addWidget(
		next_sample_button_);

	button_layout->addStretch();

	button_layout->addWidget(
		save_review_button_);

	auto* lower_widget = new QWidget(page);
	auto* lower_layout = new QVBoxLayout(lower_widget);

	lower_layout->setContentsMargins(0, 0, 0, 0);
	lower_layout->setSpacing(8);

	lower_layout->addWidget(details_group_box);
	lower_layout->addWidget(review_group_box);
	lower_layout->addWidget(review_history_group_box);
	lower_layout->addWidget(sample_value_error_label_);
	lower_layout->addLayout(button_layout);

	auto* lower_scroll_area =
		new QScrollArea(page);

	lower_scroll_area->setWidgetResizable(true);
	lower_scroll_area->setWidget(lower_widget);

	page_layout->addWidget(
		sample_statistics_label_);

	page_layout->addWidget(
		sample_table_widget_,
		3);

	page_layout->addWidget(
		lower_scroll_area,
		2);

	sample_confirmation_page_index_ =
		task_tab_widget_->addTab(
			page,
			tr("样本确认"));

	connect(
		sample_table_widget_,
		&QTableWidget::itemSelectionChanged,
		this,
		&RemoteSamplingValidator::
		HandleSampleTableSelectionChanged);

	connect(
		previous_sample_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandlePreviousSample);

	connect(
		next_sample_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleNextSample);

	connect(
		save_review_button_,
		&QPushButton::clicked,
		this,
		[this]() {
			SaveCurrentReview();
		});

	connect(
		ground_truth_label_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			MarkReviewFormDirty();
		});

	connect(
		reviewer_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			MarkReviewFormDirty();
		});

	connect(
		review_note_text_edit_,
		&QPlainTextEdit::textChanged,
		this,
		&RemoteSamplingValidator::
		MarkReviewFormDirty);

	connect(
		review_status_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			MarkReviewFormDirty();
		});
	connect(
		confidence_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			HandleCalculateQuality();
		});

	connect(
		image_condition_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			HandleCalculateQuality();
		});

	connect(
		location_condition_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			HandleCalculateQuality();
		});

	connect(
		consistent_evidence_check_box_,
		&QCheckBox::toggled,
		this,
		[this](bool) {
			HandleCalculateQuality();
		});

	connect(
		severe_issue_check_box_,
		&QCheckBox::toggled,
		this,
		[this](bool) {
			HandleCalculateQuality();
		});

	connect(
		calculate_quality_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleCalculateQuality);
	connect(
		quality_level_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			MarkReviewFormDirty();
		});

	ClearSelectedSample();
}

void RemoteSamplingValidator::CreateDockWidgets() {
	layer_dock_widget_ = new QDockWidget(tr("图层列表"), this);
	layer_dock_widget_->setObjectName("layer_dock_widget");
	layer_dock_widget_->setAllowedAreas(
		Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
	layer_dock_widget_->setMinimumWidth(220);

	auto* layer_contents = new QWidget(layer_dock_widget_);
	auto* layer_layout = new QVBoxLayout(layer_contents);
	layer_layout->setContentsMargins(4, 4, 4, 4);

	layer_tree_widget_ = new QTreeWidget(layer_contents);
	layer_tree_widget_->setObjectName("layer_tree_widget");
	layer_tree_widget_->setHeaderLabel(tr("图层"));

	layer_tree_widget_->setSelectionMode(
		QAbstractItemView::SingleSelection);

	connect(
		layer_tree_widget_,
		&QTreeWidget::itemChanged,
		this,
		&RemoteSamplingValidator::
		HandleLayerItemChanged);

	connect(
		layer_tree_widget_,
		&QTreeWidget::currentItemChanged,
		this,
		&RemoteSamplingValidator::
		HandleCurrentLayerChanged);

	layer_layout->addWidget(layer_tree_widget_);
	layer_dock_widget_->setWidget(layer_contents);
	addDockWidget(Qt::LeftDockWidgetArea, layer_dock_widget_);

	log_dock_widget_ = new QDockWidget(tr("日志"), this);
	log_dock_widget_->setObjectName("log_dock_widget");
	log_dock_widget_->setAllowedAreas(
		Qt::BottomDockWidgetArea | Qt::TopDockWidgetArea);
	log_dock_widget_->setMinimumHeight(140);

	auto* log_contents = new QWidget(log_dock_widget_);
	auto* log_layout = new QVBoxLayout(log_contents);
	log_layout->setContentsMargins(4, 4, 4, 4);

	log_text_edit_ = new QPlainTextEdit(log_contents);
	log_text_edit_->setObjectName("log_text_edit");
	log_text_edit_->setReadOnly(true);
	log_text_edit_->setUndoRedoEnabled(false);
	log_text_edit_->setMaximumBlockCount(2000);
	log_text_edit_->setPlaceholderText(tr("运行日志将在此显示"));

	log_layout->addWidget(log_text_edit_);
	log_dock_widget_->setWidget(log_contents);
	addDockWidget(Qt::BottomDockWidgetArea, log_dock_widget_);

	AppendLog(tr("[系统] 主界面初始化完成。"));
}

void RemoteSamplingValidator::CreateMenus() {
	auto* file_menu = menuBar()->addMenu(tr("文件(&F)"));
	file_menu->setObjectName("file_menu");
	file_menu->addAction(new_task_action_);
	file_menu->addAction(open_task_action_);
	file_menu->addAction(save_task_action_);
	file_menu->addSeparator();
	file_menu->addAction(exit_action_);

	auto* data_menu = menuBar()->addMenu(tr("数据(&D)"));
	data_menu->setObjectName("data_menu");
	data_menu->addAction(add_classification_map_action_);
	data_menu->addAction(add_study_area_action_);
	data_menu->addAction(import_sample_points_action_);
	data_menu->addAction(export_sample_points_action_);

	auto* view_menu = menuBar()->addMenu(tr("视图(&V)"));
	view_menu->setObjectName("view_menu");

	QAction* layer_view_action = layer_dock_widget_->toggleViewAction();
	layer_view_action->setObjectName("action_toggle_layer_dock");
	layer_view_action->setText(tr("图层列表"));

	QAction* log_view_action = log_dock_widget_->toggleViewAction();
	log_view_action->setObjectName("action_toggle_log_dock");
	log_view_action->setText(tr("日志窗口"));

	view_menu->addAction(layer_view_action);
	view_menu->addAction(log_view_action);

	auto* tools_menu =
		menuBar()->addMenu(tr("工具(&T)"));

	tools_menu->setObjectName("tools_menu");

	tools_menu->addAction(zoom_in_action_);
	tools_menu->addAction(zoom_out_action_);
	tools_menu->addAction(pan_action_);
	tools_menu->addSeparator();
	tools_menu->addAction(
		fit_classification_action_);
	tools_menu->addAction(
		fit_study_area_action_);

	auto* help_menu = menuBar()->addMenu(tr("帮助(&H)"));
	help_menu->setObjectName("help_menu");
	help_menu->addAction(about_action_);
}

void RemoteSamplingValidator::CreateToolBar() {
	QToolBar* tool_bar = ui_->mainToolBar;
	tool_bar->setObjectName("main_tool_bar");
	tool_bar->setWindowTitle(tr("主工具栏"));
	tool_bar->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea);
	tool_bar->setMovable(true);
	tool_bar->setToolButtonStyle(Qt::ToolButtonTextOnly);

	tool_bar->clear();
	tool_bar->addAction(new_task_action_);
	tool_bar->addAction(open_task_action_);
	tool_bar->addAction(save_task_action_);
	tool_bar->addSeparator();
	tool_bar->addAction(add_classification_map_action_);
	tool_bar->addAction(add_study_area_action_);
	tool_bar->addAction(import_sample_points_action_);
	tool_bar->addAction(export_sample_points_action_);
	tool_bar->addSeparator();
	tool_bar->addAction(zoom_in_action_);
	tool_bar->addAction(zoom_out_action_);
	tool_bar->addAction(pan_action_);
	tool_bar->addSeparator();
	tool_bar->addAction(
		fit_classification_action_);
	tool_bar->addAction(
		fit_study_area_action_);
}

void RemoteSamplingValidator::InitializeStatusBar() {
	statusBar()->setObjectName("status_bar");
	statusBar()->showMessage(tr("就绪"));
}

void RemoteSamplingValidator::ShowAboutDialog() {
	const QString method_text =
		sampling::SamplingMethodToString(
			sampling::SamplingMethod::kSimpleRandom);
	QMessageBox::about(
		this,
		tr("关于"),
		tr("自动化遥感抽样验证软件\n\n"
			"当前已接入学生B第1-21天底层接口。\n"
			"可用抽样方法示例：%1").arg(method_text));
}
