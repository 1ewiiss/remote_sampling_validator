#include "project_file.h"

#include <cmath>
#include <limits>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>

namespace sampling {
namespace {

constexpr int kSchemaVersion = 1;

bool IsKnownSamplingMethod(const QString& text) {
    return text == "unknown" || text == "simple_random" || text == "systematic"
           || text == "stratified" || text == "cluster";
}

bool IsKnownReviewStatus(const QString& text) {
    return text == "Pending" || text == "Accepted"
           || text == "Rejected" || text == "Uncertain";
}

bool IsKnownQualityLevel(const QString& text) {
    return text == "A" || text == "B" || text == "C" || text == "D" || text == "E";
}

QJsonObject SampleToJson(const Sample& sample) {
    return {
        {"sample_id", sample.sample_id},
        {"x", sample.x},
        {"y", sample.y},
        {"sampling_method", SamplingMethodToString(sample.sampling_method)},
        {"classified_label", sample.classified_label},
        {"ground_truth_label", sample.ground_truth_label},
        {"stratum_id", sample.stratum_id},
        {"cluster_id", sample.cluster_id},
        {"review_status", ReviewStatusToString(sample.review_status)},
        {"quality_score", sample.quality_score},
        {"is_very_confident", sample.is_very_confident},
        {"is_pure_location", sample.is_pure_location},
        {"has_clear_imagery", sample.has_clear_imagery},
        {"has_consistent_evidence", sample.has_consistent_evidence},
        {"has_boundary_or_mixed_pixel", sample.has_boundary_or_mixed_pixel},
        {"has_severe_issue", sample.has_severe_issue},
        {"quality_level", QualityLevelToString(sample.quality_level)},
        {"note", sample.note},
    };
}

bool ReadRequiredString(const QJsonObject& object, const char* key, QString* value) {
    const QJsonValue json_value = object.value(QLatin1String(key));
    if (!json_value.isString()) {
        return false;
    }
    *value = json_value.toString();
    return true;
}

bool ReadRequiredInteger(const QJsonObject& object, const char* key, int* value) {
    const QJsonValue json_value = object.value(QLatin1String(key));
    if (!json_value.isDouble()) {
        return false;
    }
    const double number = json_value.toDouble();
    if (!std::isfinite(number) || std::floor(number) != number
        || number < std::numeric_limits<int>::min()
        || number > std::numeric_limits<int>::max()) {
        return false;
    }
    *value = static_cast<int>(number);
    return true;
}

bool ReadRequiredDouble(const QJsonObject& object, const char* key, double* value) {
    const QJsonValue json_value = object.value(QLatin1String(key));
    if (!json_value.isDouble()) {
        return false;
    }
    const double number = json_value.toDouble();
    if (!std::isfinite(number)) {
        return false;
    }
    *value = number;
    return true;
}

OperationResult SampleFromJson(const QJsonValue& value, int index, Sample* sample) {
    if (!value.isObject()) {
        return OperationResult::Fail(QString("Project sample %1 is not an object").arg(index));
    }
    const QJsonObject object = value.toObject();

    Sample parsed_sample;
    QString sampling_method;
    QString review_status;
    QString quality_level;
    if (!ReadRequiredInteger(object, "sample_id", &parsed_sample.sample_id)
        || !ReadRequiredDouble(object, "x", &parsed_sample.x)
        || !ReadRequiredDouble(object, "y", &parsed_sample.y)
        || !ReadRequiredString(object, "sampling_method", &sampling_method)
        || !ReadRequiredInteger(object, "classified_label", &parsed_sample.classified_label)
        || !ReadRequiredInteger(object, "ground_truth_label", &parsed_sample.ground_truth_label)
        || !ReadRequiredString(object, "stratum_id", &parsed_sample.stratum_id)
        || !ReadRequiredString(object, "cluster_id", &parsed_sample.cluster_id)
        || !ReadRequiredString(object, "review_status", &review_status)
        || !ReadRequiredString(object, "quality_level", &quality_level)
        || !ReadRequiredString(object, "note", &parsed_sample.note)) {
        return OperationResult::Fail(QString("Project sample %1 has a missing or invalid field").arg(index));
    }
    if (!IsKnownSamplingMethod(sampling_method)
        || !IsKnownReviewStatus(review_status)
        || !IsKnownQualityLevel(quality_level)) {
        return OperationResult::Fail(QString("Project sample %1 has an invalid enum value").arg(index));
    }
    if (object.contains("quality_score")
        && (!ReadRequiredInteger(
                object, "quality_score", &parsed_sample.quality_score)
            || parsed_sample.quality_score < 0
            || parsed_sample.quality_score > 100)) {
        return OperationResult::Fail(
            QString("Project sample %1 has an invalid quality_score")
                .arg(index));
    }
    const char* const factor_names[] = {
        "is_very_confident",
        "is_pure_location",
        "has_clear_imagery",
        "has_consistent_evidence",
        "has_boundary_or_mixed_pixel",
        "has_severe_issue",
    };
    bool* const factor_values[] = {
        &parsed_sample.is_very_confident,
        &parsed_sample.is_pure_location,
        &parsed_sample.has_clear_imagery,
        &parsed_sample.has_consistent_evidence,
        &parsed_sample.has_boundary_or_mixed_pixel,
        &parsed_sample.has_severe_issue,
    };
    for (int factor_index = 0; factor_index < 6; ++factor_index) {
        const QJsonValue factor_value =
            object.value(QLatin1String(factor_names[factor_index]));
        if (factor_value.isUndefined()) {
            continue;
        }
        if (!factor_value.isBool()) {
            return OperationResult::Fail(
                QString("Project sample %1 has an invalid %2")
                    .arg(index)
                    .arg(factor_names[factor_index]));
        }
        *factor_values[factor_index] = factor_value.toBool();
    }

    parsed_sample.sampling_method = SamplingMethodFromString(sampling_method);
    parsed_sample.review_status = ReviewStatusFromString(review_status);
    parsed_sample.quality_level = QualityLevelFromString(quality_level);
    *sample = parsed_sample;
    return OperationResult::Ok();
}

QJsonObject ProjectToJson(const ProjectData& project) {
    QJsonArray samples;
    for (const Sample& sample : project.samples) {
        samples.push_back(SampleToJson(sample));
    }

    return {
        {"schema_version", kSchemaVersion},
        {"task_name", project.task_name},
        {"raster_path", project.raster_path},
        {"roi_path", project.roi_path},
        {"sample_path", project.sample_path},
        {"report_path", project.report_path},
        {"sampling_method", SamplingMethodToString(project.sampling_method)},
        {"sampling_parameters", project.sampling_parameters},
        {"samples", samples},
    };
}

OperationResult ProjectFromJson(const QJsonObject& object, ProjectData* project) {
    int schema_version = 0;
    if (!ReadRequiredInteger(object, "schema_version", &schema_version)) {
        return OperationResult::Fail("Project schema_version is missing or invalid");
    }
    if (schema_version != kSchemaVersion) {
        return OperationResult::Fail(QString("Unsupported project schema version: %1").arg(schema_version));
    }

    ProjectData parsed_project;
    QString sampling_method;
    if (!ReadRequiredString(object, "task_name", &parsed_project.task_name)
        || !ReadRequiredString(object, "raster_path", &parsed_project.raster_path)
        || !ReadRequiredString(object, "roi_path", &parsed_project.roi_path)
        || !ReadRequiredString(object, "sample_path", &parsed_project.sample_path)
        || !ReadRequiredString(object, "report_path", &parsed_project.report_path)
        || !ReadRequiredString(object, "sampling_method", &sampling_method)) {
        return OperationResult::Fail("Project has a missing or invalid text field");
    }
    if (!IsKnownSamplingMethod(sampling_method)) {
        return OperationResult::Fail("Project sampling_method is invalid");
    }

    const QJsonValue parameters_value = object.value("sampling_parameters");
    const QJsonValue samples_value = object.value("samples");
    if (!parameters_value.isObject() || !samples_value.isArray()) {
        return OperationResult::Fail("Project sampling_parameters or samples has an invalid type");
    }
    parsed_project.sampling_method = SamplingMethodFromString(sampling_method);
    parsed_project.sampling_parameters = parameters_value.toObject();

    const QJsonArray samples_array = samples_value.toArray();
    parsed_project.samples.reserve(samples_array.size());
    QSet<int> sample_ids;
    for (int index = 0; index < samples_array.size(); ++index) {
        Sample sample;
        const OperationResult result = SampleFromJson(samples_array[index], index + 1, &sample);
        if (!result.ok) {
            return result;
        }
        if (sample.sample_id <= 0) {
            return OperationResult::Fail(
                QString("Project sample %1 has a non-positive ID").arg(index + 1));
        }
        if (sample_ids.contains(sample.sample_id)) {
            return OperationResult::Fail(
                QString("Project sample %1 has duplicate ID %2")
                    .arg(index + 1)
                    .arg(sample.sample_id));
        }
        sample_ids.insert(sample.sample_id);
        parsed_project.samples.push_back(sample);
    }

    *project = std::move(parsed_project);
    return OperationResult::Ok();
}

}  // namespace

OperationResult ProjectFile::Save(const ProjectData& project, const QString& file_path) {
    return SaveJsonObject(ProjectToJson(project), file_path);
}

OperationResult ProjectFile::SaveJsonObject(
    const QJsonObject& object,
    const QString& file_path) {
    if (file_path.isEmpty()) {
        return OperationResult::Fail("Project output path is empty");
    }

    QSaveFile file(file_path);
    if (!file.open(QIODevice::WriteOnly)) {
        return OperationResult::Fail("Cannot open project output file: " + file.errorString());
    }
    const QByteArray json = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (file.write(json) != json.size()) {
        file.cancelWriting();
        return OperationResult::Fail("Cannot write project output file: " + file.errorString());
    }
    if (!file.commit()) {
        return OperationResult::Fail("Cannot commit project output file: " + file.errorString());
    }
    return OperationResult::Ok("Project saved successfully");
}

OperationResult ProjectFile::LoadJsonObject(
    const QString& file_path,
    QJsonObject* object) {
    if (object == nullptr) {
        return OperationResult::Fail("JSON object output is null");
    }
    if (file_path.isEmpty()) {
        return OperationResult::Fail("Project input path is empty");
    }

    QFile file(file_path);
    if (!file.open(QIODevice::ReadOnly)) {
        return OperationResult::Fail("Cannot open project input file: " + file.errorString());
    }

    QJsonParseError parse_error;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        return OperationResult::Fail("Project JSON is invalid: " + parse_error.errorString());
    }

    *object = document.object();
    return OperationResult::Ok("Project loaded successfully");
}

OperationResult ProjectFile::Load(const QString& file_path, ProjectData* project) {
    if (project == nullptr) {
        return OperationResult::Fail("Project output is null");
    }

    QJsonObject object;
    const OperationResult load_result = LoadJsonObject(file_path, &object);
    if (!load_result.ok) {
        return load_result;
    }

    ProjectData parsed_project;
    const OperationResult result = ProjectFromJson(object, &parsed_project);
    if (!result.ok) {
        return result;
    }
    *project = std::move(parsed_project);
    return OperationResult::Ok("Project loaded successfully");
}

}  // namespace sampling
