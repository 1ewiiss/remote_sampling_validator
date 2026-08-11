#include "sampling_factory.h"

#include "cluster_layer.h"
#include "cluster_sampling.h"
#include "raster_reader.h"
#include "simple_random_sampling.h"
#include "strata_layer.h"
#include "stratified_sampling.h"
#include "systematic_sampling.h"
#include "vector_reader.h"

namespace sampling {
namespace {

bool PlansMatch(
    const QVector<StratumPlanRow>& left,
    const QVector<StratumPlanRow>& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (int index = 0; index < left.size(); ++index) {
        if (left[index].stratum_id != right[index].stratum_id
            || left[index].statistic != right[index].statistic
            || left[index].planned_sample_count != right[index].planned_sample_count) {
            return false;
        }
    }
    return true;
}

OperationResult BuildStratifiedConfiguration(
    const RasterReader* raster_reader,
    const SamplingParameters& parameters,
    StrataLayer* strata_layer,
    const StrataLayer** active_strata,
    StratifiedSamplingParameters* configured_parameters) {
    if (raster_reader == nullptr || !raster_reader->IsOpen()) {
        return OperationResult::Fail("Classification raster is not open");
    }
    if (strata_layer == nullptr || active_strata == nullptr
        || configured_parameters == nullptr) {
        return OperationResult::Fail("Stratified configuration output is null");
    }

    StratifiedSamplingParameters next_parameters;
    next_parameters.sample_count = parameters.sample_count;
    next_parameters.random_seed = parameters.random_seed;
    if (parameters.allocation_method == AllocationMethod::kProportional) {
        next_parameters.allocation = StratumAllocation::kProportional;
    } else if (parameters.allocation_method == AllocationMethod::kEqual) {
        next_parameters.allocation = StratumAllocation::kEqual;
    } else {
        return OperationResult::Fail("Stratum allocation method is invalid");
    }

    const StrataLayer* next_active_strata = nullptr;
    if (parameters.stratification_source == StratificationSource::kClassificationMap) {
        next_parameters.mode = StratificationMode::kRasterClass;
    } else if (parameters.stratification_source == StratificationSource::kExternalLayer) {
        next_parameters.mode = StratificationMode::kExternalLayer;
        const OperationResult open_result = strata_layer->Open(
            parameters.stratification_layer_path,
            parameters.stratification_field,
            raster_reader->info().projection_wkt);
        if (!open_result.ok) {
            return open_result;
        }
        next_active_strata = strata_layer;
    } else {
        return OperationResult::Fail("Stratification source is invalid");
    }

    *active_strata = next_active_strata;
    *configured_parameters = next_parameters;
    return OperationResult::Ok();
}

}  // namespace

OperationResult SamplingFactory::CountAvailableClusters(
    const QString& file_path,
    const QString& id_field,
    const QString& target_projection_wkt,
    const VectorReader* roi_reader,
    int* available_cluster_count) {
    if (available_cluster_count == nullptr) {
        return OperationResult::Fail("Available cluster count output is null");
    }
    if (roi_reader == nullptr || !roi_reader->IsOpen()) {
        return OperationResult::Fail("Study area is not open");
    }
    ClusterLayer cluster_layer;
    const OperationResult result = cluster_layer.Open(
        file_path, id_field, target_projection_wkt);
    if (!result.ok) {
        return result;
    }
    int next_count = 0;
    for (const QString& cluster_id : cluster_layer.ClusterIds()) {
        if (cluster_layer.Intersects(cluster_id, roi_reader)) {
            ++next_count;
        }
    }
    *available_cluster_count = next_count;
    return OperationResult::Ok("Available clusters counted successfully");
}

OperationResult SamplingFactory::BuildStratumPlan(
    const RasterReader* raster_reader,
    const VectorReader* roi_reader,
    const SamplingParameters& parameters,
    QVector<StratumPlanRow>* plan) {
    if (plan == nullptr) {
        return OperationResult::Fail("Stratum plan output is null");
    }

    StrataLayer strata_layer;
    const StrataLayer* active_strata = nullptr;
    StratifiedSamplingParameters configured_parameters;
    const OperationResult configuration_result = BuildStratifiedConfiguration(
        raster_reader,
        parameters,
        &strata_layer,
        &active_strata,
        &configured_parameters);
    if (!configuration_result.ok) {
        return configuration_result;
    }

    StratifiedSampling algorithm(
        raster_reader, roi_reader, active_strata, configured_parameters);
    return algorithm.BuildPlan(plan);
}

OperationResult SamplingFactory::Generate(
    SamplingMethod method,
    const RasterReader* raster_reader,
    const VectorReader* roi_reader,
    const SamplingParameters& parameters,
    QVector<Sample>* samples,
    const QVector<StratumPlanRow>* expected_plan) {
    return Generate(
        method,
        raster_reader,
        roi_reader,
        parameters,
        samples,
        expected_plan,
        {});
}

OperationResult SamplingFactory::Generate(
    SamplingMethod method,
    const RasterReader* raster_reader,
    const VectorReader* roi_reader,
    const SamplingParameters& parameters,
    QVector<Sample>* samples,
    const QVector<StratumPlanRow>* expected_plan,
    const std::function<bool()>& cancellation) {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }

    if (method == SamplingMethod::kSimpleRandom) {
        SimpleRandomSamplingParameters configured_parameters;
        configured_parameters.sample_count = parameters.sample_count;
        configured_parameters.random_seed = parameters.random_seed;
        SimpleRandomSampling algorithm(
            raster_reader, roi_reader, configured_parameters, cancellation);
        return algorithm.Generate(samples);
    }

    if (method == SamplingMethod::kSystematic) {
        SystematicSamplingParameters configured_parameters;
        configured_parameters.spacing_x = parameters.x_spacing;
        configured_parameters.spacing_y = parameters.y_spacing;
        configured_parameters.random_start = parameters.use_random_start_offset;
        configured_parameters.random_seed = parameters.random_seed;
        SystematicSampling algorithm(
            raster_reader, roi_reader, configured_parameters, cancellation);
        return algorithm.Generate(samples);
    }

    if (method == SamplingMethod::kStratified) {
        StrataLayer strata_layer;
        const StrataLayer* active_strata = nullptr;
        StratifiedSamplingParameters configured_parameters;
        const OperationResult configuration_result = BuildStratifiedConfiguration(
            raster_reader,
            parameters,
            &strata_layer,
            &active_strata,
            &configured_parameters);
        if (!configuration_result.ok) {
            return configuration_result;
        }
        StratifiedSampling algorithm(
            raster_reader,
            roi_reader,
            active_strata,
            configured_parameters,
            cancellation);
        if (expected_plan != nullptr) {
            QVector<StratumPlanRow> current_plan;
            const OperationResult plan_result = algorithm.BuildPlan(&current_plan);
            if (!plan_result.ok) {
                return plan_result;
            }
            if (!PlansMatch(current_plan, *expected_plan)) {
                return OperationResult::Fail(
                    "Stratum data changed after the sampling plan was previewed");
            }
        }
        return algorithm.Generate(samples);
    }

    if (method == SamplingMethod::kCluster) {
        if (raster_reader == nullptr || !raster_reader->IsOpen()) {
            return OperationResult::Fail("Classification raster is not open");
        }
        ClusterLayer cluster_layer;
        const OperationResult open_result = cluster_layer.Open(
            parameters.cluster_layer_path,
            parameters.cluster_id_field,
            raster_reader->info().projection_wkt);
        if (!open_result.ok) {
            return open_result;
        }
        ClusterSamplingParameters configured_parameters;
        configured_parameters.cluster_count = parameters.cluster_count;
        configured_parameters.samples_per_cluster = parameters.samples_per_cluster;
        configured_parameters.random_seed = parameters.random_seed;
        ClusterSampling algorithm(
            raster_reader,
            roi_reader,
            &cluster_layer,
            configured_parameters,
            cancellation);
        return algorithm.Generate(samples);
    }
    return OperationResult::Fail("Sampling method is invalid");
}

}  // namespace sampling
