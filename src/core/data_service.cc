#include "data_service.h"

#include <cmath>
#include <utility>

#include "accuracy_calculator.h"
#include "crs_service.h"
#include "report_exporter.h"
#include "sample_io.h"
#include "strata_layer.h"

#include <QPointF>
#include <QSet>

namespace sampling {
namespace {

void InvalidateSamplingState(ProjectData* project) {
    project->sample_path.clear();
    project->report_path.clear();
    project->sampling_method = SamplingMethod::kUnknown;
    project->sampling_parameters = QJsonObject();
    project->samples.clear();
}

void InvalidateGeneratedSamplePaths(ProjectData* project) {
    project->sample_path.clear();
    project->report_path.clear();
}

Sample* FindSampleById(QVector<Sample>* samples, int sample_id) {
    for (Sample& sample : *samples) {
        if (sample.sample_id == sample_id) {
            return &sample;
        }
    }
    return nullptr;
}

bool IsKnownReviewStatus(ReviewStatus review_status) {
    switch (review_status) {
        case ReviewStatus::kPending:
        case ReviewStatus::kAccepted:
        case ReviewStatus::kRejected:
        case ReviewStatus::kUncertain:
            return true;
    }
    return false;
}

OperationResult ValidateImportedSamples(
    const QVector<Sample>& samples) {
    QSet<int> sample_ids;
    for (int index = 0; index < samples.size(); ++index) {
        const Sample& sample = samples[index];
        if (sample.sample_id <= 0) {
            return OperationResult::Fail(
                QString("Sample row %1 has a non-positive ID")
                .arg(index + 1));
        }
        if (sample_ids.contains(sample.sample_id)) {
            return OperationResult::Fail(
                QString("Sample row %1 has duplicate ID %2")
                .arg(index + 1)
                .arg(sample.sample_id));
        }
        if (!std::isfinite(sample.x) ||
            !std::isfinite(sample.y)) {
            return OperationResult::Fail(
                QString("Sample row %1 has non-finite coordinates")
                .arg(index + 1));
        }
        sample_ids.insert(sample.sample_id);
    }
    return OperationResult::Ok();
}

bool IsValidExtent(const MapExtent& extent) {
    return std::isfinite(extent.min_x) &&
        std::isfinite(extent.min_y) &&
        std::isfinite(extent.max_x) &&
        std::isfinite(extent.max_y) &&
        extent.min_x <= extent.max_x &&
        extent.min_y <= extent.max_y;
}

}  // namespace

OperationResult DataService::LoadRaster(
    const QString& file_path,
    RasterDisplayData* display_data) {
    if (display_data == nullptr) {
        return OperationResult::Fail("Raster display output is null");
    }

    RasterReader next_reader;
    OperationResult result = next_reader.Open(file_path);
    if (!result.ok) {
        return result;
    }
    const RasterDisplayData next_display_data = next_reader.display_data();

    raster_reader_ = std::move(next_reader);
    raster_display_data_ = next_display_data;
    project_.raster_path = file_path;

    vector_reader_.Close();
    study_area_display_data_ = StudyAreaDisplayData();
    project_.roi_path.clear();
    InvalidateSamplingState(&project_);

    *display_data = std::move(next_display_data);
    return OperationResult::Ok("Raster and preview loaded successfully");
}

OperationResult DataService::LoadStudyArea(
    const QString& file_path,
    StudyAreaDisplayData* display_data) {
    if (display_data == nullptr) {
        return OperationResult::Fail("Study-area display output is null");
    }
    if (!raster_reader_.IsOpen()) {
        return OperationResult::Fail("Load a classification raster before the study area");
    }

    VectorReader next_reader;
    OperationResult result = next_reader.OpenRoi(file_path, raster_reader_.info().projection_wkt);
    if (!result.ok) {
        return result;
    }
    const StudyAreaDisplayData next_display_data = next_reader.display_data();

    vector_reader_ = std::move(next_reader);
    study_area_display_data_ = next_display_data;
    project_.roi_path = file_path;
    InvalidateSamplingState(&project_);
    *display_data = std::move(next_display_data);
    return OperationResult::Ok("Study area loaded and transformed successfully");
}

OperationResult DataService::ImportSamples(
    const SampleImportRequest& request) {
    QVector<Sample> samples;
    OperationResult result =
        SampleIo::ImportCsv(request.file_path, &samples);
    if (!result.ok) {
        return result;
    }

    result = ValidateImportedSamples(samples);
    if (!result.ok) {
        return result;
    }

    const QString source_crs = request.source_crs.trimmed();
    const QString target_crs = request.target_crs.trimmed();
    if (source_crs.isEmpty() != target_crs.isEmpty()) {
        return OperationResult::Fail(
            "Sample source and target CRS must be provided together");
    }

    if (!source_crs.isEmpty()) {
        QVector<QPointF> points;
        points.reserve(samples.size());
        for (const Sample& sample : samples) {
            points.append(QPointF(sample.x, sample.y));
        }
        result = CrsService::TransformPoints(
            source_crs, target_crs, &points);
        if (!result.ok) {
            return result;
        }
        for (int index = 0; index < samples.size(); ++index) {
            samples[index].x = points[index].x();
            samples[index].y = points[index].y();
        }
    }

    if (request.has_target_extent) {
        if (!IsValidExtent(request.target_extent)) {
            return OperationResult::Fail(
                "Sample target extent is invalid");
        }
        for (int index = 0; index < samples.size(); ++index) {
            const Sample& sample = samples[index];
            if (sample.x < request.target_extent.min_x ||
                sample.x > request.target_extent.max_x ||
                sample.y < request.target_extent.min_y ||
                sample.y > request.target_extent.max_y) {
                return OperationResult::Fail(
                    QString("Sample row %1 is outside the target extent")
                    .arg(index + 1));
            }
        }
    }

    project_.sample_path = request.file_path;
    project_.report_path.clear();
    project_.sampling_method = SamplingMethod::kUnknown;
    project_.sampling_parameters = QJsonObject();
    project_.samples = std::move(samples);
    return OperationResult::Ok("Samples imported successfully");
}

OperationResult DataService::ImportSamples(const QString& file_path) {
    SampleImportRequest request;
    request.file_path = file_path;
    return ImportSamples(request);
}

OperationResult DataService::ExportSamples(const QString& file_path) {
    const OperationResult result = SampleIo::ExportCsv(project_.samples, file_path);
    if (!result.ok) {
        return result;
    }
    project_.sample_path = file_path;
    return OperationResult::Ok("Samples exported successfully");
}

OperationResult DataService::UpdateSampleReview(
    int sample_id,
    int ground_truth_label,
    ReviewStatus review_status,
    const QString& note) {
    if (!IsKnownReviewStatus(review_status)) {
        return OperationResult::Fail("Review status is invalid");
    }
    if (ground_truth_label < -1
        || (review_status != ReviewStatus::kPending
            && ground_truth_label < 0)) {
        return OperationResult::Fail(
            "Confirmed samples require a valid ground-truth label");
    }
    Sample* sample = FindSampleById(&project_.samples, sample_id);
    if (sample == nullptr) {
        return OperationResult::Fail(
            QString("Sample %1 was not found").arg(sample_id));
    }
    Sample next_sample = *sample;
    next_sample.ground_truth_label = ground_truth_label;
    next_sample.review_status = review_status;
    next_sample.note = note;
    *sample = std::move(next_sample);
    project_.report_path.clear();
    return OperationResult::Ok("Sample review updated successfully");
}

OperationResult DataService::EvaluateSampleQuality(
    int sample_id,
    const QualityFactors& factors,
    QualityAssessment* assessment) {
    Sample* sample = FindSampleById(&project_.samples, sample_id);
    if (sample == nullptr) {
        return OperationResult::Fail(
            QString("Sample %1 was not found").arg(sample_id));
    }
    Sample next_sample = *sample;
    QualityAssessment next_assessment;
    const OperationResult result = QualityEvaluator::Apply(
        factors, &next_sample, &next_assessment);
    if (!result.ok) {
        return result;
    }
    *sample = std::move(next_sample);
    project_.report_path.clear();
    if (assessment != nullptr) {
        *assessment = next_assessment;
    }
    return result;
}

OperationResult DataService::SetSampleQualityLevel(
    int sample_id,
    QualityLevel quality_level) {
    Sample* sample = FindSampleById(&project_.samples, sample_id);
    if (sample == nullptr) {
        return OperationResult::Fail(
            QString("Sample %1 was not found").arg(sample_id));
    }
    Sample next_sample = *sample;
    const OperationResult result = QualityEvaluator::SetManualLevel(
        quality_level, &next_sample);
    if (!result.ok) {
        return result;
    }
    *sample = std::move(next_sample);
    project_.report_path.clear();
    return result;
}

OperationResult DataService::GenerateAccuracyReport(
    AccuracyReport* report) const {
    if (report == nullptr) {
        return OperationResult::Fail("Accuracy report output is null");
    }
    AccuracyReport next_report;
    next_report.task_name = project_.task_name;
    next_report.raster_path = project_.raster_path;
    next_report.roi_path = project_.roi_path;
    next_report.sampling_method = project_.sampling_method;
    const OperationResult result = AccuracyCalculator::Calculate(
        project_.samples, &next_report);
    if (!result.ok) {
        return result;
    }
    *report = std::move(next_report);
    return OperationResult::Ok("Accuracy report generated successfully");
}

OperationResult DataService::ExportAccuracyReport(
    const QString& file_path,
    AccuracyReport* report) {
    if (report == nullptr) {
        return OperationResult::Fail("Accuracy report output is null");
    }
    AccuracyReport next_report;
    OperationResult result = GenerateAccuracyReport(&next_report);
    if (!result.ok) {
        return result;
    }
    result = ReportExporter::ExportCsv(next_report, file_path);
    if (!result.ok) {
        return result;
    }
    project_.report_path = file_path;
    *report = std::move(next_report);
    return OperationResult::Ok("Accuracy report exported successfully");
}

OperationResult DataService::GenerateSimpleRandomSamples(
    const SimpleRandomSamplingParameters& parameters,
    QVector<Sample>* samples) {
    SimpleRandomSampling algorithm(&raster_reader_, &vector_reader_, parameters);
    QVector<Sample> generated_samples;
    const OperationResult result = algorithm.Generate(&generated_samples);
    if (!result.ok) {
        return result;
    }
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }

    InvalidateGeneratedSamplePaths(&project_);
    project_.sampling_method = SamplingMethod::kSimpleRandom;
    project_.sampling_parameters = {
        {"sample_count", parameters.sample_count},
        {"random_seed", QString::number(parameters.random_seed)},
        {"maximum_attempts", parameters.maximum_attempts},
    };
    project_.samples = generated_samples;
    *samples = std::move(generated_samples);
    return OperationResult::Ok("Simple random samples generated successfully");
}

OperationResult DataService::GenerateSystematicSamples(
    const SystematicSamplingParameters& parameters,
    QVector<Sample>* samples) {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }
    SystematicSampling algorithm(&raster_reader_, &vector_reader_, parameters);
    QVector<Sample> generated_samples;
    const OperationResult result = algorithm.Generate(&generated_samples);
    if (!result.ok) {
        return result;
    }

    InvalidateGeneratedSamplePaths(&project_);
    project_.sampling_method = SamplingMethod::kSystematic;
    project_.sampling_parameters = {
        {"spacing_x", parameters.spacing_x},
        {"spacing_y", parameters.spacing_y},
        {"offset_x", parameters.offset_x},
        {"offset_y", parameters.offset_y},
        {"random_start", parameters.random_start},
        {"random_seed", QString::number(parameters.random_seed)},
    };
    project_.samples = generated_samples;
    *samples = std::move(generated_samples);
    return OperationResult::Ok("Systematic samples generated successfully");
}

OperationResult DataService::GenerateRasterStratifiedSamples(
    const StratifiedSamplingParameters& parameters,
    QVector<Sample>* samples) {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }
    StratifiedSamplingParameters configured_parameters = parameters;
    configured_parameters.mode = StratificationMode::kRasterClass;
    StratifiedSampling algorithm(
        &raster_reader_, &vector_reader_, nullptr, configured_parameters);
    QVector<Sample> generated_samples;
    const OperationResult result = algorithm.Generate(&generated_samples);
    if (!result.ok) {
        return result;
    }

    InvalidateGeneratedSamplePaths(&project_);
    project_.sampling_method = SamplingMethod::kStratified;
    project_.sampling_parameters = {
        {"sample_count", configured_parameters.sample_count},
        {"stratification_mode", "raster_class"},
        {"allocation", configured_parameters.allocation == StratumAllocation::kProportional
                           ? "proportional" : "equal"},
        {"random_seed", QString::number(configured_parameters.random_seed)},
    };
    project_.samples = generated_samples;
    *samples = std::move(generated_samples);
    return OperationResult::Ok("Raster-class stratified samples generated successfully");
}

OperationResult DataService::GenerateExternalStratifiedSamples(
    const QString& strata_path,
    const QString& id_field,
    const StratifiedSamplingParameters& parameters,
    QVector<Sample>* samples) {
    if (samples == nullptr) {
        return OperationResult::Fail("Sample output is null");
    }
    if (!raster_reader_.IsOpen()) {
        return OperationResult::Fail("Load a classification raster before external strata");
    }

    StrataLayer strata_layer;
    OperationResult result = strata_layer.Open(
        strata_path, id_field, raster_reader_.info().projection_wkt);
    if (!result.ok) {
        return result;
    }
    StratifiedSamplingParameters configured_parameters = parameters;
    configured_parameters.mode = StratificationMode::kExternalLayer;
    StratifiedSampling algorithm(
        &raster_reader_, &vector_reader_, &strata_layer, configured_parameters);
    QVector<Sample> generated_samples;
    result = algorithm.Generate(&generated_samples);
    if (!result.ok) {
        return result;
    }

    InvalidateGeneratedSamplePaths(&project_);
    project_.sampling_method = SamplingMethod::kStratified;
    project_.sampling_parameters = {
        {"sample_count", configured_parameters.sample_count},
        {"stratification_mode", "external_layer"},
        {"allocation", configured_parameters.allocation == StratumAllocation::kProportional
                           ? "proportional" : "equal"},
        {"random_seed", QString::number(configured_parameters.random_seed)},
        {"strata_path", strata_path},
        {"stratum_id_field", id_field},
    };
    project_.samples = generated_samples;
    *samples = std::move(generated_samples);
    return OperationResult::Ok("External stratified samples generated successfully");
}

void DataService::SetProjectSettings(
    const QString& task_name,
    SamplingMethod sampling_method,
    const QJsonObject& sampling_parameters) {
    project_.task_name = task_name;
    project_.sampling_method = sampling_method;
    project_.sampling_parameters = sampling_parameters;
}

OperationResult DataService::SaveProject(const QString& file_path) {
    const OperationResult result = ProjectFile::Save(project_, file_path);
    if (!result.ok) {
        return result;
    }
    project_file_path_ = file_path;
    return OperationResult::Ok("Project saved successfully");
}

OperationResult DataService::LoadProject(const QString& file_path) {
    ProjectData next_project;
    OperationResult result = ProjectFile::Load(file_path, &next_project);
    if (!result.ok) {
        return result;
    }

    RasterReader next_raster_reader;
    RasterDisplayData next_raster_display_data;
    if (!next_project.raster_path.isEmpty()) {
        result = next_raster_reader.Open(next_project.raster_path);
        if (!result.ok) {
            return OperationResult::Fail("Cannot restore project raster: " + result.message);
        }
        next_raster_display_data = next_raster_reader.display_data();
    }

    VectorReader next_vector_reader;
    StudyAreaDisplayData next_study_area_display_data;
    if (!next_project.roi_path.isEmpty()) {
        if (!next_raster_reader.IsOpen()) {
            return OperationResult::Fail("Project ROI cannot be restored without a classification raster");
        }
        result = next_vector_reader.OpenRoi(
            next_project.roi_path,
            next_raster_reader.info().projection_wkt);
        if (!result.ok) {
            return OperationResult::Fail("Cannot restore project ROI: " + result.message);
        }
        next_study_area_display_data = next_vector_reader.display_data();
    }

    raster_reader_ = std::move(next_raster_reader);
    vector_reader_ = std::move(next_vector_reader);
    project_ = std::move(next_project);
    project_file_path_ = file_path;
    raster_display_data_ = std::move(next_raster_display_data);
    study_area_display_data_ = std::move(next_study_area_display_data);
    return OperationResult::Ok("Project and map layers loaded successfully");
}

void DataService::Clear() {
    raster_reader_.Close();
    vector_reader_.Close();
    project_ = ProjectData();
    project_file_path_.clear();
    raster_display_data_ = RasterDisplayData();
    study_area_display_data_ = StudyAreaDisplayData();
}

bool DataService::HasRaster() const {
    return raster_reader_.IsOpen();
}

bool DataService::HasStudyArea() const {
    return vector_reader_.IsOpen();
}

const ProjectData& DataService::project() const {
    return project_;
}

const QString& DataService::project_file_path() const {
    return project_file_path_;
}

const RasterInfo& DataService::raster_info() const {
    return raster_reader_.info();
}

const RoiInfo& DataService::roi_info() const {
    return vector_reader_.info();
}

const RasterDisplayData& DataService::raster_display_data() const {
    return raster_display_data_;
}

const StudyAreaDisplayData& DataService::study_area_display_data() const {
    return study_area_display_data_;
}

}  // namespace sampling
