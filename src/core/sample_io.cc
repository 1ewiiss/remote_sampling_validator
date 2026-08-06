#include "sample_io.h"

#include <cmath>

#include <QByteArray>
#include <QFile>
#include <QLocale>
#include <QSaveFile>
#include <QStringList>
#include <QTextCodec>

namespace sampling {
namespace {

const QStringList& CsvHeader() {
    static const QStringList kHeader = {
        "sample_id",
        "x",
        "y",
        "sampling_method",
        "classified_label",
        "ground_truth_label",
        "stratum_id",
        "cluster_id",
        "review_status",
        "quality_level",
        "note",
        "quality_score",
        "is_very_confident",
        "is_pure_location",
        "has_clear_imagery",
        "has_consistent_evidence",
        "has_boundary_or_mixed_pixel",
        "has_severe_issue",
    };
    return kHeader;
}

const QStringList& QualityScoreCsvHeader() {
    static const QStringList kHeader = {
        "sample_id", "x", "y", "sampling_method", "classified_label",
        "ground_truth_label", "stratum_id", "cluster_id", "review_status",
        "quality_level", "note", "quality_score",
    };
    return kHeader;
}

const QStringList& LegacyCsvHeader() {
    static const QStringList kHeader = {
        "sample_id",
        "x",
        "y",
        "sampling_method",
        "classified_label",
        "ground_truth_label",
        "stratum_id",
        "cluster_id",
        "review_status",
        "quality_level",
        "note",
    };
    return kHeader;
}

QString EscapeCsvField(QString value) {
    if (!value.contains(',') && !value.contains('"')
        && !value.contains('\r') && !value.contains('\n')) {
        return value;
    }

    value.replace("\"", "\"\"");
    return '"' + value + '"';
}

OperationResult ParseCsv(const QString& content, QVector<QStringList>* rows) {
    QVector<QStringList> parsed_rows;
    QStringList row;
    QString field;
    bool in_quotes = false;
    bool quote_closed = false;
    bool record_started = false;

    const auto finish_field = [&]() {
        row.push_back(field);
        field.clear();
        quote_closed = false;
        record_started = true;
    };

    const auto finish_record = [&]() {
        finish_field();
        parsed_rows.push_back(row);
        row.clear();
        record_started = false;
    };

    for (int index = 0; index < content.size(); ++index) {
        const QChar character = content[index];
        if (in_quotes) {
            if (character == '"') {
                if (index + 1 < content.size() && content[index + 1] == '"') {
                    field += '"';
                    ++index;
                } else {
                    in_quotes = false;
                    quote_closed = true;
                }
            } else {
                field += character;
            }
            record_started = true;
            continue;
        }

        if (quote_closed && character != ',' && character != '\r' && character != '\n') {
            return OperationResult::Fail("CSV has characters after a closing quote");
        }

        if (character == '"') {
            if (!field.isEmpty()) {
                return OperationResult::Fail("CSV has a quote inside an unquoted field");
            }
            in_quotes = true;
            record_started = true;
        } else if (character == ',') {
            finish_field();
        } else if (character == '\r' || character == '\n') {
            finish_record();
            if (character == '\r' && index + 1 < content.size() && content[index + 1] == '\n') {
                ++index;
            }
        } else {
            field += character;
            record_started = true;
        }
    }

    if (in_quotes) {
        return OperationResult::Fail("CSV has an unterminated quoted field");
    }
    if (record_started || !row.isEmpty() || !field.isEmpty() || quote_closed) {
        finish_record();
    }

    *rows = std::move(parsed_rows);
    return OperationResult::Ok();
}

bool ParseInteger(const QString& text, int* value) {
    bool ok = false;
    const int parsed_value = text.toInt(&ok, 10);
    if (ok) {
        *value = parsed_value;
    }
    return ok;
}

bool ParseDouble(const QString& text, double* value) {
    bool ok = false;
    const double parsed_value = QLocale::c().toDouble(text, &ok);
    if (ok && std::isfinite(parsed_value)) {
        *value = parsed_value;
        return true;
    }
    return false;
}

bool ParseSamplingMethod(const QString& text, SamplingMethod* method) {
    if (text != "unknown" && text != "simple_random" && text != "systematic"
        && text != "stratified" && text != "cluster") {
        return false;
    }
    *method = SamplingMethodFromString(text);
    return true;
}

bool ParseReviewStatus(const QString& text, ReviewStatus* status) {
    if (text != "Pending" && text != "Accepted"
        && text != "Rejected" && text != "Uncertain") {
        return false;
    }
    *status = ReviewStatusFromString(text);
    return true;
}

bool ParseQualityLevel(const QString& text, QualityLevel* level) {
    if (text != "A" && text != "B" && text != "C" && text != "D" && text != "E") {
        return false;
    }
    *level = QualityLevelFromString(text);
    return true;
}

bool ParseBoolean(const QString& text, bool* value) {
    if (text == "true") {
        *value = true;
        return true;
    }
    if (text == "false") {
        *value = false;
        return true;
    }
    return false;
}

OperationResult ParseSample(
    const QStringList& fields,
    bool has_quality_score,
    bool has_quality_factors,
    int record_number,
    Sample* sample) {
    const int expected_size = has_quality_factors
                                  ? CsvHeader().size()
                                  : has_quality_score
                                        ? QualityScoreCsvHeader().size()
                                        : LegacyCsvHeader().size();
    if (fields.size() != expected_size) {
        return OperationResult::Fail(
            QString("CSV record %1 has %2 fields; expected %3")
                .arg(record_number)
                .arg(fields.size())
                .arg(expected_size));
    }

    Sample parsed_sample;
    if (!ParseInteger(fields[0], &parsed_sample.sample_id)) {
        return OperationResult::Fail(QString("CSV record %1 has an invalid sample_id").arg(record_number));
    }
    if (!ParseDouble(fields[1], &parsed_sample.x) || !ParseDouble(fields[2], &parsed_sample.y)) {
        return OperationResult::Fail(QString("CSV record %1 has an invalid coordinate").arg(record_number));
    }
    if (!ParseSamplingMethod(fields[3], &parsed_sample.sampling_method)) {
        return OperationResult::Fail(QString("CSV record %1 has an invalid sampling_method").arg(record_number));
    }
    if (!ParseInteger(fields[4], &parsed_sample.classified_label)
        || !ParseInteger(fields[5], &parsed_sample.ground_truth_label)) {
        return OperationResult::Fail(QString("CSV record %1 has an invalid class label").arg(record_number));
    }
    parsed_sample.stratum_id = fields[6];
    parsed_sample.cluster_id = fields[7];
    if (!ParseReviewStatus(fields[8], &parsed_sample.review_status)) {
        return OperationResult::Fail(QString("CSV record %1 has an invalid review_status").arg(record_number));
    }
    if (!ParseQualityLevel(fields[9], &parsed_sample.quality_level)) {
        return OperationResult::Fail(QString("CSV record %1 has an invalid quality_level").arg(record_number));
    }
    parsed_sample.note = fields[10];
    if (has_quality_score
        && (!ParseInteger(fields[11], &parsed_sample.quality_score)
            || parsed_sample.quality_score < 0
            || parsed_sample.quality_score > 100)) {
        return OperationResult::Fail(
            QString("CSV record %1 has an invalid quality_score")
                .arg(record_number));
    }
    if (has_quality_factors) {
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
        for (int index = 0; index < 6; ++index) {
            if (!ParseBoolean(fields[12 + index], factor_values[index])) {
                return OperationResult::Fail(
                    QString("CSV record %1 has an invalid %2")
                        .arg(record_number)
                        .arg(factor_names[index]));
            }
        }
    }
    *sample = parsed_sample;
    return OperationResult::Ok();
}

}  // namespace

OperationResult SampleIo::ExportCsv(const QVector<Sample>& samples, const QString& file_path) {
    if (file_path.isEmpty()) {
        return OperationResult::Fail("CSV output path is empty");
    }

    QStringList lines;
    lines.reserve(samples.size() + 1);
    lines.push_back(CsvHeader().join(','));
    for (const Sample& sample : samples) {
        const QStringList fields = {
            QString::number(sample.sample_id),
            QString::number(sample.x, 'g', 17),
            QString::number(sample.y, 'g', 17),
            SamplingMethodToString(sample.sampling_method),
            QString::number(sample.classified_label),
            QString::number(sample.ground_truth_label),
            sample.stratum_id,
            sample.cluster_id,
            ReviewStatusToString(sample.review_status),
            QualityLevelToString(sample.quality_level),
            sample.note,
            QString::number(sample.quality_score),
            sample.is_very_confident ? "true" : "false",
            sample.is_pure_location ? "true" : "false",
            sample.has_clear_imagery ? "true" : "false",
            sample.has_consistent_evidence ? "true" : "false",
            sample.has_boundary_or_mixed_pixel ? "true" : "false",
            sample.has_severe_issue ? "true" : "false",
        };

        QStringList escaped_fields;
        escaped_fields.reserve(fields.size());
        for (const QString& field : fields) {
            escaped_fields.push_back(EscapeCsvField(field));
        }
        lines.push_back(escaped_fields.join(','));
    }

    QSaveFile file(file_path);
    if (!file.open(QIODevice::WriteOnly)) {
        return OperationResult::Fail("Cannot open CSV output file: " + file.errorString());
    }

    QByteArray output = QByteArray::fromHex("efbbbf");
    output += lines.join("\r\n").toUtf8();
    output += "\r\n";
    if (file.write(output) != output.size()) {
        file.cancelWriting();
        return OperationResult::Fail("Cannot write CSV output file: " + file.errorString());
    }
    if (!file.commit()) {
        return OperationResult::Fail("Cannot commit CSV output file: " + file.errorString());
    }
    return OperationResult::Ok("Samples exported successfully");
}

OperationResult SampleIo::ImportCsv(const QString& file_path, QVector<Sample>* samples) {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }

    QFile file(file_path);
    if (!file.open(QIODevice::ReadOnly)) {
        return OperationResult::Fail("Cannot open CSV input file: " + file.errorString());
    }
    QByteArray bytes = file.readAll();
    if (bytes.startsWith(QByteArray::fromHex("efbbbf"))) {
        bytes.remove(0, 3);
    }

    QTextCodec::ConverterState state;
    const QString content = QTextCodec::codecForName("UTF-8")->toUnicode(
        bytes.constData(), bytes.size(), &state);
    if (state.invalidChars > 0) {
        return OperationResult::Fail("CSV input is not valid UTF-8");
    }

    QVector<QStringList> rows;
    const OperationResult parse_result = ParseCsv(content, &rows);
    if (!parse_result.ok) {
        return parse_result;
    }
    if (rows.isEmpty()
        || (rows.front() != CsvHeader()
            && rows.front() != QualityScoreCsvHeader()
            && rows.front() != LegacyCsvHeader())) {
        return OperationResult::Fail("CSV header does not match the Sample schema");
    }
    const bool has_quality_factors = rows.front() == CsvHeader();
    const bool has_quality_score = has_quality_factors
                                   || rows.front() == QualityScoreCsvHeader();

    QVector<Sample> parsed_samples;
    parsed_samples.reserve(rows.size() - 1);
    for (int index = 1; index < rows.size(); ++index) {
        Sample sample;
        const OperationResult sample_result = ParseSample(
            rows[index], has_quality_score, has_quality_factors, index + 1, &sample);
        if (!sample_result.ok) {
            return sample_result;
        }
        parsed_samples.push_back(sample);
    }

    *samples = std::move(parsed_samples);
    return OperationResult::Ok("Samples imported successfully");
}

}  // namespace sampling
