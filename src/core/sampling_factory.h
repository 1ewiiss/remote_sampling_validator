#ifndef SRC_CORE_SAMPLING_FACTORY_H_
#define SRC_CORE_SAMPLING_FACTORY_H_

#include "core_types.h"

namespace sampling {

class RasterReader;
class VectorReader;

class SamplingFactory {
public:
    static OperationResult CountAvailableClusters(
        const QString& file_path,
        const QString& id_field,
        const QString& target_projection_wkt,
        const VectorReader* roi_reader,
        int* available_cluster_count);

    static OperationResult BuildStratumPlan(
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const SamplingParameters& parameters,
        QVector<StratumPlanRow>* plan);

    static OperationResult Generate(
        SamplingMethod method,
        const RasterReader* raster_reader,
        const VectorReader* roi_reader,
        const SamplingParameters& parameters,
        QVector<Sample>* samples,
        const QVector<StratumPlanRow>* expected_plan = nullptr);
};

}  // namespace sampling

#endif  // SRC_CORE_SAMPLING_FACTORY_H_
