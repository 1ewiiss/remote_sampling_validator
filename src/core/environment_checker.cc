#include "environment_checker.h"

#include <cmath>

#include <gdal_priv.h>
#include <ogr_api.h>
#include <proj.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QStringList>

namespace sampling {
namespace {

bool HasDriver(const char* driver_name) {
    return GetGDALDriverManager()->GetDriverByName(driver_name) != nullptr;
}

QString FindDataPath(
    const char* config_name,
    const char* environment_name,
    const char* legacy_environment_name,
    const QString& directory_name,
    const QString& marker_file_name) {
    QStringList candidates;

    const char* configured_path =
        CPLGetConfigOption(config_name, nullptr);
    if (configured_path != nullptr) {
        candidates.append(QString::fromUtf8(configured_path));
    }

    candidates.append(
        QString::fromLocal8Bit(qgetenv(environment_name)));
    if (legacy_environment_name != nullptr) {
        candidates.append(
            QString::fromLocal8Bit(
                qgetenv(legacy_environment_name)));
    }

    const QString application_directory =
        QCoreApplication::applicationDirPath();
    if (!application_directory.isEmpty()) {
        const QDir directory(application_directory);
        candidates.append(directory.filePath(directory_name));
        candidates.append(
            directory.filePath("share/" + directory_name));
        candidates.append(
            directory.filePath("../share/" + directory_name));
    }

    const QString vcpkg_installed_directory =
        QString::fromLocal8Bit(qgetenv("VCPKG_INSTALLED_DIR"));
    if (!vcpkg_installed_directory.isEmpty()) {
        candidates.append(
            QDir(vcpkg_installed_directory)
            .filePath(
                "x64-windows-v142/share/" +
                directory_name));
    }

    const QString local_app_data =
        QString::fromLocal8Bit(qgetenv("LOCALAPPDATA"));
    if (!local_app_data.isEmpty()) {
        candidates.append(
            QDir(local_app_data).filePath(
                "vcpkg/remote_sampling_validator/"
                "x64-windows-v142/share/" +
                directory_name));
    }

    for (const QString& candidate : candidates) {
        if (candidate.isEmpty()) {
            continue;
        }

        const QString normalized_path =
            QDir::cleanPath(candidate);
        if (QFileInfo(
                QDir(normalized_path)
                .filePath(marker_file_name))
                .isFile()) {
            return normalized_path;
        }
    }

    return {};
}

QString FindProjDataPath() {
    return FindDataPath(
        "PROJ_DATA",
        "PROJ_DATA",
        "PROJ_LIB",
        QStringLiteral("proj"),
        QStringLiteral("proj.db"));
}

QString FindGdalDataPath() {
    return FindDataPath(
        "GDAL_DATA",
        "GDAL_DATA",
        nullptr,
        QStringLiteral("gdal"),
        QStringLiteral("gdalvrt.xsd"));
}

bool CanTransformWithProj(QString* error_message) {
    const QString proj_data_path = FindProjDataPath();
    QByteArray encoded_proj_data_path;
    if (!proj_data_path.isEmpty()) {
        encoded_proj_data_path = proj_data_path.toUtf8();
        CPLSetConfigOption(
            "PROJ_DATA",
            encoded_proj_data_path.constData());
    }

    PJ_CONTEXT* context = proj_context_create();
    if (context == nullptr) {
        *error_message = "PROJ context creation failed";
        return false;
    }

    if (!encoded_proj_data_path.isEmpty()) {
        const char* search_paths[] = {
            encoded_proj_data_path.constData(),
        };
        proj_context_set_search_paths(context, 1, search_paths);
    }

    PJ* raw_transform = proj_create_crs_to_crs(context, "EPSG:4326", "EPSG:3857", nullptr);
    if (raw_transform == nullptr) {
        proj_context_destroy(context);
        *error_message = "PROJ EPSG:4326 to EPSG:3857 transform creation failed";
        return false;
    }

    PJ* transform = proj_normalize_for_visualization(context, raw_transform);
    proj_destroy(raw_transform);
    if (transform == nullptr) {
        proj_context_destroy(context);
        *error_message = "PROJ transform normalization failed";
        return false;
    }

    PJ_COORD input = proj_coord(116.391, 39.907, 0.0, 0.0);
    PJ_COORD output = proj_trans(transform, PJ_FWD, input);
    const bool ok = std::isfinite(output.xy.x) && std::isfinite(output.xy.y);

    proj_destroy(transform);
    proj_context_destroy(context);

    if (!ok) {
        *error_message = "PROJ transform returned invalid coordinates";
    }
    return ok;
}

}  // namespace

EnvironmentCheckResult EnvironmentChecker::Run() {
    const QString gdal_data_path = FindGdalDataPath();
    if (!gdal_data_path.isEmpty()) {
        const QByteArray encoded_gdal_data_path =
            gdal_data_path.toUtf8();
        CPLSetConfigOption(
            "GDAL_DATA",
            encoded_gdal_data_path.constData());
    }

    GDALAllRegister();
    OGRRegisterAll();

    QStringList missing_drivers;
    if (!HasDriver("GTiff")) {
        missing_drivers.append("GTiff");
    }
    if (!HasDriver("ESRI Shapefile")) {
        missing_drivers.append("ESRI Shapefile");
    }
    if (!HasDriver("GeoJSON")) {
        missing_drivers.append("GeoJSON");
    }

    if (!missing_drivers.isEmpty()) {
        return {false, "GDAL missing drivers: " + missing_drivers.join(", ")};
    }

    QString proj_error;
    if (!CanTransformWithProj(&proj_error)) {
        return {false, proj_error};
    }

    const QString message = QString("Qt %1 + GDAL %2 + PROJ verification OK")
                                .arg(QLibraryInfo::version().toString(), GDALVersionInfo("RELEASE_NAME"));
    return {true, message};
}

}  // namespace sampling
