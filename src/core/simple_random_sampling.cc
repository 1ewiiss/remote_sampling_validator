#include "simple_random_sampling.h"

#include <algorithm>
#include <limits>
#include <random>

#include "vector_reader.h"

namespace sampling {

SimpleRandomSampling::SimpleRandomSampling(
    const RasterReader* raster_reader,
    const VectorReader* roi_reader,
    const SimpleRandomSamplingParameters& parameters,
    const std::function<bool()>& cancellation)
    : SamplingEngine(raster_reader, roi_reader, cancellation),
      parameters_(parameters) {}

OperationResult SimpleRandomSampling::Generate(QVector<Sample>* samples) const {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }
    const OperationResult reader_result = ValidateReaders();
    if (!reader_result.ok) {
        return reader_result;
    }
    if (parameters_.sample_count <= 0) {
        return OperationResult::Fail("Sample count must be positive");
    }

    const int automatic_attempts = parameters_.sample_count > std::numeric_limits<int>::max() / 1000
                                       ? std::numeric_limits<int>::max()
                                       : std::max(10000, parameters_.sample_count * 1000);
    const int maximum_attempts = parameters_.maximum_attempts > 0
                                     ? parameters_.maximum_attempts
                                     : automatic_attempts;
    if (maximum_attempts < parameters_.sample_count) {
        return OperationResult::Fail("Maximum attempts is smaller than sample count");
    }

    const VectorExtent& extent = roi_reader_->info().extent;
    std::mt19937_64 random_engine(parameters_.random_seed);
    std::uniform_real_distribution<double> x_distribution(extent.min_x, extent.max_x);
    std::uniform_real_distribution<double> y_distribution(extent.min_y, extent.max_y);

    QVector<Sample> generated_samples;
    generated_samples.reserve(parameters_.sample_count);
    for (int attempt = 0;
         attempt < maximum_attempts && generated_samples.size() < parameters_.sample_count;
         ++attempt) {
        if (IsCancellationRequested()) {
            return OperationResult::Fail("Sampling cancelled");
        }
        const double x = x_distribution(random_engine);
        const double y = y_distribution(random_engine);
        if (!roi_reader_->Contains(x, y)) {
            continue;
        }

        std::optional<Sample> sample;
        const OperationResult sample_result = BuildSample(
            x,
            y,
            generated_samples.size() + 1,
            SamplingMethod::kSimpleRandom,
            &sample);
        if (!sample_result.ok) {
            return sample_result;
        }
        if (sample) {
            generated_samples.push_back(std::move(*sample));
        }
    }

    if (generated_samples.size() != parameters_.sample_count) {
        return OperationResult::Fail(
            QString("Could generate only %1 of %2 random samples within %3 attempts")
                .arg(generated_samples.size())
                .arg(parameters_.sample_count)
                .arg(maximum_attempts));
    }

    *samples = std::move(generated_samples);
    return OperationResult::Ok("Simple random samples generated successfully");
}

}  // namespace sampling
