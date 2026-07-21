#include "../src/core/project_file.h"

#include <cmath>
#include <filesystem>
#include <iostream>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

namespace {

bool ExpectTrue(bool condition, const char* message) {
    if (condition) {
        return true;
    }
    std::cerr << "FAIL: " << message << '\n';
    return false;
}
bool SamplesEqual(const sampling::Sample& actual, const sampling::Sample& expected) {
    return actual.sample_id == expected.sample_id
           && std::abs(actual.x - expected.x) < 1e-12
           && std::abs(actual.y - expected.y) < 1e-12
           && actual.sampling_method == expected.sampling_method
           && actual.classified_label == expected.classified_label
           && actual.ground_truth_label == expected.ground_truth_label
           && actual.stratum_id == expected.stratum_id
           && actual.cluster_id == expected.cluster_id
           && actual.review_status == expected.review_status
           && actual.quality_level == expected.quality_level
           && actual.note == expected.note;
}

bool ProjectsEqual(const sampling::ProjectData& actual, const sampling::ProjectData& expected) {
    if (actual.task_name != expected.task_name
        || actual.raster_path != expected.raster_path
        || actual.roi_path != expected.roi_path
        || actual.sample_path != expected.sample_path
        || actual.report_path != expected.report_path
        || actual.sampling_method != expected.sampling_method
        || actual.sampling_parameters != expected.sampling_parameters
        || actual.samples.size() != expected.samples.size()) {
        return false;
    }
    for (int index = 0; index < actual.samples.size(); ++index) {
        if (!SamplesEqual(actual.samples[index], expected.samples[index])) {
            return false;
        }
    }
    return true;
}

QString TestDirectoryPath() {
    const auto path = std::filesystem::temp_directory_path()
                      / "remote_sampling_validator_project_file_test";
    return QString::fromStdWString(path.wstring());
}

bool WriteBytes(const QString& file_path, const QByteArray& content) {
    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(content) == content.size();
}

sampling::ProjectData MakeProject() {
    sampling::ProjectData project;
    project.task_name = QString::fromUtf8("东北森林验证任务");
    project.raster_path = "D:/data/classification.tif";
    project.roi_path = "D:/data/roi.geojson";
    project.sample_path = "D:/data/samples.csv";
    project.report_path = "D:/data/report.csv";
    project.sampling_method = sampling::SamplingMethod::kSystematic;
    project.sampling_parameters.insert("sample_count", 250);
    project.sampling_parameters.insert("random_seed", 20260716);
    project.sampling_parameters.insert("random_start", true);
    project.sampling_parameters.insert(
        "spacing",
        QJsonObject{{"x", 30.5}, {"y", 40.25}});

    sampling::Sample sample;
    sample.sample_id = 88;
    sample.x = 123.45678901234567;
    sample.y = 45.67890123456789;
    sample.sampling_method = sampling::SamplingMethod::kSystematic;
    sample.classified_label = 4;
    sample.ground_truth_label = 5;
    sample.stratum_id = QString::fromUtf8("森林");
    sample.cluster_id = "cluster-9";
    sample.review_status = sampling::ReviewStatus::kUncertain;
    sample.quality_level = sampling::QualityLevel::kB;
    sample.note = QString::fromUtf8("需要二次确认");
    project.samples.push_back(sample);
    return project;
}

QJsonObject MakeValidationTaskJson() {
    return {
        {"format", "remote_sampling_validator_project"},
        {"version", 3},
        {"task_name", "forest-validation"},
        {"paths", QJsonObject{
            {"classification_map", "D:/data/classification.tif"},
            {"study_area", "D:/data/study_area.geojson"},
            {"samples", "D:/data/samples.csv"},
            {"report", "D:/data/report.csv"},
        }},
        {"sampling_design", QJsonObject{
            {"method", "stratified"},
            {"parameters", QJsonObject{
                {"sample_count", 120},
                {"random_seed", 20260721},
            }},
        }},
        {"samples", QJsonArray{
            QJsonObject{
                {"sample_id", 17},
                {"x", 123.456},
                {"y", 45.678},
                {"review_status", "Accepted"},
            },
        }},
        {"review_records", QJsonArray{
            QJsonObject{
                {"sample_id", 17},
                {"reviewer", "reviewer-a"},
                {"note", "confirmed"},
            },
        }},
        {"layer_visibility", QJsonObject{
            {"classification_map", true},
            {"study_area", false},
            {"samples", true},
        }},
        {"current_page_index", 2},
    };
}

}  // namespace

int main() {
    const QString test_directory = TestDirectoryPath();
    QDir(test_directory).removeRecursively();
    if (!QDir().mkpath(test_directory)) {
        std::cerr << "FAIL: could not create project file test directory\n";
        return 1;
    }

    const QJsonObject expected_json = MakeValidationTaskJson();
    const QString json_path = test_directory + "/validation_task.json";
    sampling::OperationResult json_result =
        sampling::ProjectFile::SaveJsonObject(expected_json, json_path);
    bool ok = ExpectTrue(json_result.ok, json_result.message.toUtf8().constData());

    QJsonObject loaded_json{{"stale", true}};
    json_result = sampling::ProjectFile::LoadJsonObject(json_path, &loaded_json);
    ok = ExpectTrue(json_result.ok, json_result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(loaded_json == expected_json,
                    "generic JSON round-trip should preserve the complete A-style object") && ok;

    json_result = sampling::ProjectFile::SaveJsonObject(expected_json, QString());
    ok = ExpectTrue(!json_result.ok, "generic JSON save should reject an empty path") && ok;
    json_result = sampling::ProjectFile::SaveJsonObject(
        expected_json,
        test_directory + "/missing/validation_task.json");
    ok = ExpectTrue(!json_result.ok,
                    "generic JSON save should fail when the parent directory is missing") && ok;

    const QJsonObject preserved_json{{"preserved", QJsonObject{{"value", 42}}}};
    loaded_json = preserved_json;
    json_result = sampling::ProjectFile::LoadJsonObject(QString(), &loaded_json);
    ok = ExpectTrue(!json_result.ok && loaded_json == preserved_json,
                    "empty JSON path should fail without changing output") && ok;
    json_result = sampling::ProjectFile::LoadJsonObject(
        test_directory + "/missing.json",
        &loaded_json);
    ok = ExpectTrue(!json_result.ok && loaded_json == preserved_json,
                    "missing JSON file should fail without changing output") && ok;

    const QString malformed_json_path = test_directory + "/malformed.json";
    ok = ExpectTrue(WriteBytes(malformed_json_path, "{not json"),
                    "malformed generic JSON should be written") && ok;
    json_result = sampling::ProjectFile::LoadJsonObject(malformed_json_path, &loaded_json);
    ok = ExpectTrue(!json_result.ok && loaded_json == preserved_json,
                    "malformed JSON should fail without changing output") && ok;
    ok = ExpectTrue(!sampling::ProjectFile::LoadJsonObject(json_path, nullptr).ok,
                    "generic JSON load should reject a null output") && ok;

    const sampling::ProjectData expected_project = MakeProject();
    const QString project_path = test_directory + "/validation_task.rsvproj";
    sampling::OperationResult result = sampling::ProjectFile::Save(expected_project, project_path);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;

    QFile saved_file(project_path);
    ok = ExpectTrue(saved_file.open(QIODevice::ReadOnly), "saved project should be readable") && ok;
    QJsonParseError parse_error;
    const QJsonDocument saved_document = QJsonDocument::fromJson(saved_file.readAll(), &parse_error);
    ok = ExpectTrue(parse_error.error == QJsonParseError::NoError && saved_document.isObject(),
                    "saved project should be valid JSON") && ok;
    ok = ExpectTrue(saved_document.object().value("schema_version").toInt() == 1,
                    "saved project should use schema version 1") && ok;

    sampling::ProjectData loaded_project;
    result = sampling::ProjectFile::Load(project_path, &loaded_project);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(ProjectsEqual(loaded_project, expected_project),
                    "project round-trip should preserve all state") && ok;

    sampling::ProjectData preserved_project = expected_project;
    preserved_project.task_name = "preserved";
    result = sampling::ProjectFile::Load(test_directory + "/missing.rsvproj", &preserved_project);
    ok = ExpectTrue(!result.ok && preserved_project.task_name == "preserved",
                    "missing project should fail without changing output") && ok;
    ok = ExpectTrue(!sampling::ProjectFile::Load(project_path, nullptr).ok,
                    "null project output should be rejected") && ok;

    const QString malformed_path = test_directory + "/malformed.rsvproj";
    ok = ExpectTrue(WriteBytes(malformed_path, "{not json"),
                    "malformed project should be written") && ok;
    result = sampling::ProjectFile::Load(malformed_path, &preserved_project);
    ok = ExpectTrue(!result.ok, "malformed JSON should be rejected") && ok;

    QJsonObject unsupported = saved_document.object();
    unsupported.insert("schema_version", 2);
    const QString unsupported_path = test_directory + "/unsupported.rsvproj";
    ok = ExpectTrue(WriteBytes(unsupported_path, QJsonDocument(unsupported).toJson()),
                    "unsupported project should be written") && ok;
    result = sampling::ProjectFile::Load(unsupported_path, &preserved_project);
    ok = ExpectTrue(!result.ok, "unsupported schema version should be rejected") && ok;

    QJsonObject missing_field = saved_document.object();
    missing_field.remove("task_name");
    const QString missing_field_path = test_directory + "/missing_field.rsvproj";
    ok = ExpectTrue(WriteBytes(missing_field_path, QJsonDocument(missing_field).toJson()),
                    "missing-field project should be written") && ok;
    result = sampling::ProjectFile::Load(missing_field_path, &preserved_project);
    ok = ExpectTrue(!result.ok, "missing required field should be rejected") && ok;
    ok = ExpectTrue(preserved_project.task_name == "preserved",
                    "every failed load should preserve output") && ok;

    result = sampling::ProjectFile::Save(
        expected_project,
        test_directory + "/missing/output.rsvproj");
    ok = ExpectTrue(!result.ok, "save to a missing directory should fail") && ok;

    QDir(test_directory).removeRecursively();
    return ok ? 0 : 1;
}
