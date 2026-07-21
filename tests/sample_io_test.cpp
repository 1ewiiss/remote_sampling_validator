#include "../src/core/sample_io.h"

#include <cmath>
#include <filesystem>
#include <iostream>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QString>
#include <QVector>

namespace {

bool ExpectTrue(bool condition, const char* message) {
    if (condition) {
        return true;
    }
    std::cerr << "FAIL: " << message << '\n';
    return false;
}
bool ExpectEqual(const QString& actual, const QString& expected, const char* message) {
    if (actual == expected) {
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

QString TestDirectoryPath() {
    const auto path = std::filesystem::temp_directory_path()
                      / "remote_sampling_validator_sample_io_test";
    return QString::fromStdWString(path.wstring());
}

bool WriteUtf8(const QString& file_path, const QByteArray& content) {
    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(content) == content.size();
}

}  // namespace

int main() {
    const QString test_directory = TestDirectoryPath();
    QDir(test_directory).removeRecursively();
    if (!QDir().mkpath(test_directory)) {
        std::cerr << "FAIL: could not create sample IO test directory\n";
        return 1;
    }

    sampling::Sample first;
    first.sample_id = 101;
    first.x = 123.12345678901234;
    first.y = -45.98765432109876;
    first.sampling_method = sampling::SamplingMethod::kStratified;
    first.classified_label = 7;
    first.ground_truth_label = 9;
    first.stratum_id = QString::fromUtf8("森林层");
    first.cluster_id = "cluster-1";
    first.review_status = sampling::ReviewStatus::kAccepted;
    first.quality_level = sampling::QualityLevel::kA;
    first.note = QString::fromUtf8("森林, \"复核\"\n第二行");

    sampling::Sample second;
    second.sample_id = 102;
    second.x = 0.0;
    second.y = 1.0;

    const QVector<sampling::Sample> expected_samples = {first, second};
    const QString csv_path = test_directory + "/samples.csv";
    sampling::OperationResult result = sampling::SampleIo::ExportCsv(expected_samples, csv_path);
    bool ok = ExpectTrue(result.ok, result.message.toUtf8().constData());

    QFile exported_file(csv_path);
    ok = ExpectTrue(exported_file.open(QIODevice::ReadOnly), "exported CSV should be readable") && ok;
    const QByteArray exported_bytes = exported_file.readAll();
    ok = ExpectTrue(exported_bytes.startsWith(QByteArray::fromHex("efbbbf")),
                    "CSV should start with an UTF-8 BOM for Excel") && ok;
    ok = ExpectTrue(exported_bytes.contains("sample_id,x,y,sampling_method"),
                    "CSV should contain the required header") && ok;
    ok = ExpectTrue(exported_bytes.contains("\"\""),
                    "embedded quotes should be escaped") && ok;

    QVector<sampling::Sample> imported_samples;
    result = sampling::SampleIo::ImportCsv(csv_path, &imported_samples);
    ok = ExpectTrue(result.ok, result.message.toUtf8().constData()) && ok;
    ok = ExpectTrue(imported_samples.size() == expected_samples.size(),
                    "round-trip should preserve sample count") && ok;
    if (imported_samples.size() == expected_samples.size()) {
        for (int index = 0; index < imported_samples.size(); ++index) {
            ok = ExpectTrue(SamplesEqual(imported_samples[index], expected_samples[index]),
                            "round-trip should preserve every sample field") && ok;
        }
    }

    const QString empty_path = test_directory + "/empty.csv";
    result = sampling::SampleIo::ExportCsv({}, empty_path);
    ok = ExpectTrue(result.ok, "empty sample list should export a header-only CSV") && ok;
    imported_samples = {first};
    result = sampling::SampleIo::ImportCsv(empty_path, &imported_samples);
    ok = ExpectTrue(result.ok && imported_samples.isEmpty(),
                    "header-only CSV should import as an empty list") && ok;

    QVector<sampling::Sample> preserved_samples = {first};
    result = sampling::SampleIo::ImportCsv(test_directory + "/missing.csv", &preserved_samples);
    ok = ExpectTrue(!result.ok && preserved_samples.size() == 1
                        && SamplesEqual(preserved_samples.front(), first),
                    "failed import should preserve the caller's samples") && ok;
    ok = ExpectTrue(!sampling::SampleIo::ImportCsv(csv_path, nullptr).ok,
                    "null sample output should be rejected") && ok;

    const QString bad_header_path = test_directory + "/bad_header.csv";
    ok = ExpectTrue(WriteUtf8(bad_header_path, "id,x\r\n1,2\r\n"),
                    "bad header test file should be written") && ok;
    result = sampling::SampleIo::ImportCsv(bad_header_path, &preserved_samples);
    ok = ExpectTrue(!result.ok, "incorrect CSV header should be rejected") && ok;

    const QByteArray valid_header =
        "sample_id,x,y,sampling_method,classified_label,ground_truth_label,"
        "stratum_id,cluster_id,review_status,quality_level,note\r\n";
    const QString bad_number_path = test_directory + "/bad_number.csv";
    ok = ExpectTrue(WriteUtf8(bad_number_path,
                              valid_header + "1,not-a-number,2,simple_random,3,-1,,,Pending,C,ok\r\n"),
                    "bad number test file should be written") && ok;
    result = sampling::SampleIo::ImportCsv(bad_number_path, &preserved_samples);
    ok = ExpectTrue(!result.ok, "invalid coordinate should be rejected") && ok;

    const QString bad_enum_path = test_directory + "/bad_enum.csv";
    ok = ExpectTrue(WriteUtf8(bad_enum_path,
                              valid_header + "1,1,2,simple_random,3,-1,,,Maybe,Z,ok\r\n"),
                    "bad enum test file should be written") && ok;
    result = sampling::SampleIo::ImportCsv(bad_enum_path, &preserved_samples);
    ok = ExpectTrue(!result.ok, "invalid review status or quality level should be rejected") && ok;
    ok = ExpectTrue(preserved_samples.size() == 1 && SamplesEqual(preserved_samples.front(), first),
                    "all failed imports should preserve existing output") && ok;

    const QString invalid_directory_path = test_directory + "/missing/output.csv";
    result = sampling::SampleIo::ExportCsv(expected_samples, invalid_directory_path);
    ok = ExpectTrue(!result.ok, "export to a missing directory should fail") && ok;

    QDir(test_directory).removeRecursively();
    return ok ? 0 : 1;
}
