#include "sampling_engine.h"

#include <cmath>

#include "raster_reader.h"
#include "vector_reader.h"

namespace sampling {

SamplingEngine::SamplingEngine(
    const RasterReader* raster_reader,
    const VectorReader* roi_reader,
    const std::function<bool()>& cancellation)
    : raster_reader_(raster_reader),
      roi_reader_(roi_reader),
      cancellation_(cancellation) {}

bool SamplingEngine::IsCancellationRequested() const {
    return cancellation_ && cancellation_();
}

OperationResult SamplingEngine::ValidateReaders() const {
    if (raster_reader_ == nullptr || !raster_reader_->IsOpen()) {
        return OperationResult::Fail("Classification raster is not open");
    }
    if (roi_reader_ == nullptr || !roi_reader_->IsOpen()) {
        return OperationResult::Fail("Study area is not open");
    }
    const VectorExtent& extent = roi_reader_->info().extent;
    if (!std::isfinite(extent.min_x) || !std::isfinite(extent.min_y)
        || !std::isfinite(extent.max_x) || !std::isfinite(extent.max_y)
        || extent.min_x >= extent.max_x || extent.min_y >= extent.max_y) {
        return OperationResult::Fail("Study-area extent is invalid");
    }
    return OperationResult::Ok();
}

OperationResult SamplingEngine::BuildSample(
    double x,
    double y,
    int sample_id,
    SamplingMethod method,
    std::optional<Sample>* sample) const {
    if (sample == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }

    double column = 0.0;
    double row = 0.0;
    OperationResult value_result = raster_reader_->GeoToPixel(
        x, y, &column, &row);
    if (!value_result.ok) {
        return value_result;
    }
    if (!std::isfinite(column) || !std::isfinite(row)) {
        return OperationResult::Fail("Sample coordinate is not finite");
    }

    const RasterInfo& raster = raster_reader_->info();
    if (column < 0.0 || column >= raster.width || row < 0.0 || row >= raster.height) {
        sample->reset();
        return OperationResult::Ok();
    }

    int classified_label = -1;
    bool is_no_data = false;
    value_result = raster_reader_->GetPixelValue(
        static_cast<int>(std::floor(column)),
        static_cast<int>(std::floor(row)),
        &classified_label,
        &is_no_data);
    if (!value_result.ok) {
        return value_result;
    }
    if (is_no_data) {
        sample->reset();
        return OperationResult::Ok();
    }

    Sample next_sample;
    next_sample.sample_id = sample_id;
    next_sample.x = x;
    next_sample.y = y;
    next_sample.sampling_method = method;
    next_sample.classified_label = classified_label;
    *sample = next_sample;
    return OperationResult::Ok();
}

}  // namespace sampling
