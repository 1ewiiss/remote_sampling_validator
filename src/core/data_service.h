#ifndef SRC_CORE_DATA_SERVICE_H_
#define SRC_CORE_DATA_SERVICE_H_

#include <QJsonObject>
#include <QString>

#include "map_display_types.h"
#include "project_file.h"
#include "quality_evaluator.h"
#include "raster_reader.h"
#include "simple_random_sampling.h"
#include "stratified_sampling.h"
#include "systematic_sampling.h"
#include "vector_reader.h"

namespace sampling {

// Immutable parameters for importing sample CSV coordinates. Empty source
// and target CRS values preserve the legacy path-only behavior; otherwise
// both definitions are required and coordinates are transformed atomically.
struct SampleImportRequest {
    QString file_path;
    QString source_crs;
    QString target_crs;
    MapExtent target_extent;
    bool has_target_extent = false;
};

/**
 * @brief Owns the loaded project model and coordinates core persistence work.
 *
 * Returned references remain owned by this service and are invalidated by a
 * successful load or Clear(). Operations validate into temporary values before
 * replacing live project state, preserving v1-v5 project and 11/12/18-column
 * CSV compatibility. Instances are not safe for concurrent mutation.
 */
class DataService {
public:
    /**
     * @brief Loads raster and replaces current state only after validation succeeds.
     */
    OperationResult LoadRaster(const QString& file_path, RasterDisplayData* display_data);
    /**
     * @brief Loads study area and replaces current state only after validation succeeds.
     */
    OperationResult LoadStudyArea(const QString& file_path, StudyAreaDisplayData* display_data);
    /**
     * @brief Imports samples after format and coordinate validation.
     */
    OperationResult ImportSamples(const SampleImportRequest& request);
    /**
     * @brief Imports samples after format and coordinate validation.
     */
    OperationResult ImportSamples(const QString& file_path);
    /**
     * @brief Exports samples to the requested destination.
     */
    OperationResult ExportSamples(const QString& file_path);
    /**
     * @brief Updates sample review to match current model state.
     */
    OperationResult UpdateSampleReview(
        int sample_id,
        int ground_truth_label,
        ReviewStatus review_status,
        const QString& note);
    /**
     * @brief Evaluates sample quality and returns a complete assessment.
     */
    OperationResult EvaluateSampleQuality(
        int sample_id,
        const QualityFactors& factors,
        QualityAssessment* assessment = nullptr);
    /**
     * @brief Updates sample quality level and its dependent state.
     */
    OperationResult SetSampleQualityLevel(
        int sample_id,
        QualityLevel quality_level);
    /**
     * @brief Generates accuracy report and publishes complete output only on success.
     */
    OperationResult GenerateAccuracyReport(AccuracyReport* report) const;
    /**
     * @brief Exports accuracy report to the requested destination.
     */
    OperationResult ExportAccuracyReport(
        const QString& file_path,
        AccuracyReport* report);
    /**
     * @brief Generates simple random samples and publishes complete output only on success.
     */
    OperationResult GenerateSimpleRandomSamples(
        const SimpleRandomSamplingParameters& parameters,
        QVector<Sample>* samples);
    /**
     * @brief Generates systematic samples and publishes complete output only on success.
     */
    OperationResult GenerateSystematicSamples(
        const SystematicSamplingParameters& parameters,
        QVector<Sample>* samples);
    /**
     * @brief Generates raster stratified samples and publishes complete output only on success.
     */
    OperationResult GenerateRasterStratifiedSamples(
        const StratifiedSamplingParameters& parameters,
        QVector<Sample>* samples);
    /**
     * @brief Generates external stratified samples and publishes complete output only on success.
     */
    OperationResult GenerateExternalStratifiedSamples(
        const QString& strata_path,
        const QString& id_field,
        const StratifiedSamplingParameters& parameters,
        QVector<Sample>* samples);

    /**
     * @brief Updates project settings and its dependent state.
     */
    void SetProjectSettings(
        const QString& task_name,
        SamplingMethod sampling_method,
        const QJsonObject& sampling_parameters);

    /**
     * @brief Saves project while preserving the previous destination on failure.
     */
    OperationResult SaveProject(const QString& file_path);
    /**
     * @brief Loads project and replaces current state only after validation succeeds.
     */
    OperationResult LoadProject(const QString& file_path);
    /**
     * @brief Clears requested state and invalidates dependent state.
     */
    void Clear();

    /**
     * @brief Reports whether has raster is currently true.
     */
    bool HasRaster() const;
    /**
     * @brief Reports whether has study area is currently true.
     */
    bool HasStudyArea() const;
    /**
     * @brief Provides the project interface contract.
     */
    const ProjectData& project() const;
    /**
     * @brief Provides the project_file_path interface contract.
     */
    const QString& project_file_path() const;
    /**
     * @brief Provides the raster_info interface contract.
     */
    const RasterInfo& raster_info() const;
    /**
     * @brief Provides the roi_info interface contract.
     */
    const RoiInfo& roi_info() const;
    /**
     * @brief Provides the raster_display_data interface contract.
     */
    const RasterDisplayData& raster_display_data() const;
    /**
     * @brief Provides the study_area_display_data interface contract.
     */
    const StudyAreaDisplayData& study_area_display_data() const;

private:
    RasterReader raster_reader_;
    VectorReader vector_reader_;
    ProjectData project_;
    QString project_file_path_;
    RasterDisplayData raster_display_data_;
    StudyAreaDisplayData study_area_display_data_;
};

}  // namespace sampling

#endif  // SRC_CORE_DATA_SERVICE_H_
