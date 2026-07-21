#ifndef SRC_CORE_SAMPLING_ENGINE_H_
#define SRC_CORE_SAMPLING_ENGINE_H_

#include <QVector>

#include "core_types.h"

namespace sampling {

class RasterReader;
class VectorReader;

class SamplingEngine {
public:
    virtual ~SamplingEngine() = default;
    virtual OperationResult Generate(QVector<Sample>* samples) const = 0;

protected:
    SamplingEngine(const RasterReader* raster_reader, const VectorReader* roi_reader);

    OperationResult ValidateReaders() const;
    OperationResult BuildSample(
        double x,
        double y,
        int sample_id,
        SamplingMethod method,
        Sample* sample) const;

    const RasterReader* raster_reader_ = nullptr;
    const VectorReader* roi_reader_ = nullptr;
};

}  // namespace sampling

#endif  // SRC_CORE_SAMPLING_ENGINE_H_
