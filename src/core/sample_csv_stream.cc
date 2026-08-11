#include "sample_csv_stream.h"

#include <cmath>

#include <QLocale>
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

QByteArray EncodeSample(const Sample& sample) {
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
    return (escaped_fields.join(',') + "\r\n").toUtf8();
}

OperationResult DecodeUtf8(const QByteArray& bytes, QString* text) {
    QTextCodec::ConverterState state;
    *text = QTextCodec::codecForName("UTF-8")->toUnicode(
        bytes.constData(), bytes.size(), &state);
    if (state.invalidChars > 0) {
        return OperationResult::Fail("CSV input is not valid UTF-8");
    }
    return OperationResult::Ok();
}

OperationResult ParseRecord(const QString& content, QStringList* fields) {
    QStringList parsed_fields;
    QString field;
    bool in_quotes = false;
    bool quote_closed = false;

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
            continue;
        }

        if (quote_closed && character != ',') {
            return OperationResult::Fail(
                "CSV has characters after a closing quote");
        }
        if (character == '"') {
            if (!field.isEmpty()) {
                return OperationResult::Fail(
                    "CSV has a quote inside an unquoted field");
            }
            in_quotes = true;
        } else if (character == ',') {
            parsed_fields.push_back(field);
            field.clear();
            quote_closed = false;
        } else if (character == '\r' || character == '\n') {
            return OperationResult::Fail("CSV has an unexpected record separator");
        } else {
            field += character;
        }
    }

    if (in_quotes) {
        return OperationResult::Fail("CSV has an unterminated quoted field");
    }
    parsed_fields.push_back(field);
    *fields = std::move(parsed_fields);
    return OperationResult::Ok();
}

void UpdateQuoteState(
    const QByteArray& bytes,
    bool* in_quotes,
    bool* at_field_start) {
    for (int index = 0; index < bytes.size(); ++index) {
        const char character = bytes[index];
        if (*in_quotes) {
            if (character == '"') {
                if (index + 1 < bytes.size() && bytes[index + 1] == '"') {
                    ++index;
                } else {
                    *in_quotes = false;
                }
            }
            continue;
        }

        if (character == '"' && *at_field_start) {
            *in_quotes = true;
            *at_field_start = false;
        } else if (character == ',') {
            *at_field_start = true;
        } else if (character != '\r' && character != '\n') {
            *at_field_start = false;
        }
    }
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
    if (text != "A" && text != "B" && text != "C" && text != "D"
        && text != "E") {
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
    qint64 record_number,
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
        return OperationResult::Fail(
            QString("CSV record %1 has an invalid sample_id")
                .arg(record_number));
    }
    if (!ParseDouble(fields[1], &parsed_sample.x)
        || !ParseDouble(fields[2], &parsed_sample.y)) {
        return OperationResult::Fail(
            QString("CSV record %1 has an invalid coordinate")
                .arg(record_number));
    }
    if (!ParseSamplingMethod(fields[3], &parsed_sample.sampling_method)) {
        return OperationResult::Fail(
            QString("CSV record %1 has an invalid sampling_method")
                .arg(record_number));
    }
    if (!ParseInteger(fields[4], &parsed_sample.classified_label)
        || !ParseInteger(fields[5], &parsed_sample.ground_truth_label)) {
        return OperationResult::Fail(
            QString("CSV record %1 has an invalid class label")
                .arg(record_number));
    }
    parsed_sample.stratum_id = fields[6];
    parsed_sample.cluster_id = fields[7];
    if (!ParseReviewStatus(fields[8], &parsed_sample.review_status)) {
        return OperationResult::Fail(
            QString("CSV record %1 has an invalid review_status")
                .arg(record_number));
    }
    if (!ParseQualityLevel(fields[9], &parsed_sample.quality_level)) {
        return OperationResult::Fail(
            QString("CSV record %1 has an invalid quality_level")
                .arg(record_number));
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

SampleCsvStreamReader::~SampleCsvStreamReader() {
    Close();
}

OperationResult SampleCsvStreamReader::Open(const QString& path) {
    Close();
    file_.setFileName(path);
    if (!file_.open(QIODevice::ReadOnly)) {
        return OperationResult::Fail(
            "Cannot open CSV input file: " + file_.errorString());
    }

    open_ = true;
    first_record_ = true;
    has_quality_score_ = false;
    has_quality_factors_ = false;
    rows_read_ = 0;
    positive_sample_ids_.clear();

    QStringList header;
    bool has_header = false;
    const OperationResult read_result = ReadRecord(&header, &has_header);
    if (!read_result.ok) {
        Close();
        return read_result;
    }
    if (!has_header
        || (header != CsvHeader()
            && header != QualityScoreCsvHeader()
            && header != LegacyCsvHeader())) {
        Close();
        return OperationResult::Fail(
            "CSV header does not match the Sample schema");
    }

    has_quality_factors_ = header == CsvHeader();
    has_quality_score_ = has_quality_factors_
                         || header == QualityScoreCsvHeader();
    return OperationResult::Ok("CSV input opened successfully");
}

OperationResult SampleCsvStreamReader::ReadNext(
    Sample* sample,
    bool* has_value) {
    if (sample == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }
    if (has_value == nullptr) {
        return OperationResult::Fail("Sample availability output is null");
    }
    *has_value = false;
    if (!open_) {
        return OperationResult::Fail("CSV input is not open");
    }

    QStringList fields;
    bool has_record = false;
    const OperationResult read_result = ReadRecord(&fields, &has_record);
    if (!read_result.ok || !has_record) {
        return read_result;
    }

    Sample parsed_sample;
    const qint64 record_number = rows_read_ + 2;
    const OperationResult parse_result = ParseSample(
        fields,
        has_quality_score_,
        has_quality_factors_,
        record_number,
        &parsed_sample);
    if (!parse_result.ok) {
        return parse_result;
    }
    if (parsed_sample.sample_id > 0
        && positive_sample_ids_.contains(parsed_sample.sample_id)) {
        return OperationResult::Fail(
            QString("CSV record %1 has a duplicate sample_id")
                .arg(record_number));
    }
    if (parsed_sample.sample_id > 0) {
        positive_sample_ids_.insert(parsed_sample.sample_id);
    }

    *sample = parsed_sample;
    *has_value = true;
    ++rows_read_;
    return OperationResult::Ok();
}

qint64 SampleCsvStreamReader::rows_read() const {
    return rows_read_;
}

void SampleCsvStreamReader::Close() {
    if (file_.isOpen()) {
        file_.close();
    }
    open_ = false;
    first_record_ = true;
    has_quality_score_ = false;
    has_quality_factors_ = false;
    positive_sample_ids_.clear();
}

OperationResult SampleCsvStreamReader::ReadRecord(
    QStringList* fields,
    bool* has_record) {
    *has_record = false;
    // A logical CSV record may span physical lines while a quoted note is
    // open; retaining only this record keeps memory bounded for large files.
    QByteArray bytes;
    bool in_quotes = false;
    bool at_field_start = true;
    while (true) {
        if (file_.atEnd()) {
            if (bytes.isEmpty()) {
                return OperationResult::Ok();
            }
            if (in_quotes) {
                return OperationResult::Fail(
                    "CSV has an unterminated quoted field");
            }
            break;
        }

        const QByteArray physical_line = file_.readLine();
        if (physical_line.isEmpty() && file_.error() != QFileDevice::NoError) {
            return OperationResult::Fail(
                "Cannot read CSV input file: " + file_.errorString());
        }
        bytes += physical_line;
        UpdateQuoteState(physical_line, &in_quotes, &at_field_start);
        if (!in_quotes) {
            break;
        }
    }

    if (bytes.endsWith('\n')) {
        bytes.chop(1);
        if (bytes.endsWith('\r')) {
            bytes.chop(1);
        }
    }
    if (first_record_) {
        first_record_ = false;
        if (bytes.startsWith(QByteArray::fromHex("efbbbf"))) {
            bytes.remove(0, 3);
        }
    }

    QString content;
    const OperationResult decode_result = DecodeUtf8(bytes, &content);
    if (!decode_result.ok) {
        return decode_result;
    }
    const OperationResult parse_result = ParseRecord(content, fields);
    if (!parse_result.ok) {
        return parse_result;
    }
    *has_record = true;
    return OperationResult::Ok();
}

SampleCsvStreamWriter::~SampleCsvStreamWriter() {
    Cancel();
}

OperationResult SampleCsvStreamWriter::Open(const QString& final_path) {
    Cancel();
    if (final_path.isEmpty()) {
        return OperationResult::Fail("CSV output path is empty");
    }

    // QSaveFile writes beside the destination and replaces it only in Commit,
    // so cancellation and write errors cannot expose a truncated legacy CSV.
    file_.setFileName(final_path);
    if (!file_.open(QIODevice::WriteOnly)) {
        return OperationResult::Fail(
            "Cannot open CSV output file: " + file_.errorString());
    }
    open_ = true;

    QByteArray header = QByteArray::fromHex("efbbbf");
    header += CsvHeader().join(',').toUtf8();
    header += "\r\n";
    if (file_.write(header) != header.size()) {
        const QString error = file_.errorString();
        Cancel();
        return OperationResult::Fail(
            "Cannot write CSV output file: " + error);
    }
    return OperationResult::Ok("CSV output opened successfully");
}

OperationResult SampleCsvStreamWriter::Write(const Sample& sample) {
    if (!open_) {
        return OperationResult::Fail("CSV output is not open");
    }
    const QByteArray record = EncodeSample(sample);
    if (file_.write(record) != record.size()) {
        return OperationResult::Fail(
            "Cannot write CSV output file: " + file_.errorString());
    }
    return OperationResult::Ok();
}

OperationResult SampleCsvStreamWriter::Commit() {
    if (!open_) {
        return OperationResult::Fail("CSV output is not open");
    }
    if (!file_.commit()) {
        open_ = false;
        return OperationResult::Fail(
            "Cannot commit CSV output file: " + file_.errorString());
    }
    open_ = false;
    return OperationResult::Ok("Samples exported successfully");
}

void SampleCsvStreamWriter::Cancel() {
    if (open_ || file_.isOpen()) {
        file_.cancelWriting();
    }
    open_ = false;
}

}  // namespace sampling
