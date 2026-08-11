#include "sample_io.h"

#include "sample_csv_stream.h"

namespace sampling {

OperationResult SampleIo::ExportCsv(
    const QVector<Sample>& samples,
    const QString& file_path) {
    SampleCsvStreamWriter writer;
    OperationResult result = writer.Open(file_path);
    if (!result.ok) {
        return result;
    }
    for (const Sample& sample : samples) {
        result = writer.Write(sample);
        if (!result.ok) {
            writer.Cancel();
            return result;
        }
    }
    return writer.Commit();
}

OperationResult SampleIo::ImportCsv(
    const QString& file_path,
    QVector<Sample>* samples) {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }

    SampleCsvStreamReader reader;
    OperationResult result = reader.Open(file_path);
    if (!result.ok) {
        return result;
    }

    QVector<Sample> parsed_samples;
    while (true) {
        Sample sample;
        bool has_value = false;
        result = reader.ReadNext(&sample, &has_value);
        if (!result.ok) {
            return result;
        }
        if (!has_value) {
            break;
        }
        parsed_samples.push_back(std::move(sample));
    }

    *samples = std::move(parsed_samples);
    return OperationResult::Ok("Samples imported successfully");
}

}  // namespace sampling
