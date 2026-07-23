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

class DataService {
public:
    OperationResult LoadRaster(const QString& file_path, RasterDisplayData* display_data);
    OperationResult LoadStudyArea(const QString& file_path, StudyAreaDisplayData* display_data);
    OperationResult ImportSamples(const QString& file_path);
    OperationResult ExportSamples(const QString& file_path);
    OperationResult UpdateSampleReview(
        int sample_id,
        int ground_truth_label,
        ReviewStatus review_status,
        const QString& note);
    OperationResult EvaluateSampleQuality(
        int sample_id,
        const QualityFactors& factors,
        QualityAssessment* assessment = nullptr);
    OperationResult SetSampleQualityLevel(
        int sample_id,
        QualityLevel quality_level);
    OperationResult GenerateAccuracyReport(AccuracyReport* report) const;
    OperationResult ExportAccuracyReport(
        const QString& file_path,
        AccuracyReport* report);
    OperationResult GenerateSimpleRandomSamples(
        const SimpleRandomSamplingParameters& parameters,
        QVector<Sample>* samples);
    OperationResult GenerateSystematicSamples(
        const SystematicSamplingParameters& parameters,
        QVector<Sample>* samples);
    OperationResult GenerateRasterStratifiedSamples(
        const StratifiedSamplingParameters& parameters,
        QVector<Sample>* samples);
    OperationResult GenerateExternalStratifiedSamples(
        const QString& strata_path,
        const QString& id_field,
        const StratifiedSamplingParameters& parameters,
        QVector<Sample>* samples);

    void SetProjectSettings(
        const QString& task_name,
        SamplingMethod sampling_method,
        const QJsonObject& sampling_parameters);

    OperationResult SaveProject(const QString& file_path);
    OperationResult LoadProject(const QString& file_path);
    void Clear();

    bool HasRaster() const;
    bool HasStudyArea() const;
    const ProjectData& project() const;
    const QString& project_file_path() const;
    const RasterInfo& raster_info() const;
    const RoiInfo& roi_info() const;
    const RasterDisplayData& raster_display_data() const;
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
