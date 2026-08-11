#include "environment_checker.h"

#include <cmath>

#include <gdal_priv.h>
#include <proj.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QStringList>

#include "gdal_runtime.h"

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
    const QString& marker_file_name,
    const QString& executable_directory) {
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

    if (!executable_directory.isEmpty()) {
        const QDir directory(executable_directory);
        candidates.append(directory.filePath(directory_name));
        candidates.append(
            directory.filePath("share/" + directory_name));
        candidates.append(
            directory.filePath("../share/" + directory_name));
    }

    const QDir current_directory = QDir::current();
    candidates.append(
        current_directory.filePath(
            "vcpkg_installed/x64-windows-v142/share/" +
            directory_name));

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

QString DefaultProjDataPath() {
    PJ_CONTEXT* context = proj_context_create();
    if (context == nullptr) {
        return {};
    }
    const char* database_path =
        proj_context_get_database_path(context);
    const QString directory = database_path == nullptr
        ? QString()
        : QFileInfo(QString::fromUtf8(database_path)).absolutePath();
    proj_context_destroy(context);
    return directory;
}

QString DefaultGdalDataPath() {
    const char* marker_path =
        CPLFindFile("gdal", "gdalvrt.xsd");
    return marker_path == nullptr
        ? QString()
        : QFileInfo(QString::fromUtf8(marker_path)).absolutePath();
}

bool CanTransformWithProj(
    const QString& proj_data_path,
    QString* error_message) {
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
    GisDataDirectories directories;
    const OperationResult resolve_result =
        ResolveDataDirectories(
            QCoreApplication::applicationDirPath(),
            &directories);
    if (!resolve_result.ok) {
        return {false, resolve_result.message};
    }

    const QByteArray encoded_gdal_data_path =
        directories.gdal_data.toUtf8();
    const QByteArray encoded_proj_data_path =
        directories.proj_data.toUtf8();
    CPLSetConfigOption(
        "GDAL_DATA",
        encoded_gdal_data_path.constData());
    CPLSetConfigOption(
        "PROJ_DATA",
        encoded_proj_data_path.constData());
    CPLSetConfigOption(
        "PROJ_LIB",
        encoded_proj_data_path.constData());

    EnsureGdalInitialized();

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
    if (!CanTransformWithProj(
            directories.proj_data,
            &proj_error)) {
        return {false, proj_error};
    }

    const QString message = QString("Qt %1 + GDAL %2 + PROJ verification OK")
                                .arg(QLibraryInfo::version().toString(), GDALVersionInfo("RELEASE_NAME"));
    return {true, message};
}

OperationResult EnvironmentChecker::ResolveDataDirectories(
    const QString& executable_directory,
    GisDataDirectories* directories) {
    if (directories == nullptr) {
        return OperationResult::Fail(
            "GIS data directory output is null");
    }

    GisDataDirectories resolved;
    resolved.gdal_data = FindDataPath(
        "GDAL_DATA",
        "GDAL_DATA",
        nullptr,
        QStringLiteral("gdal"),
        QStringLiteral("gdalvrt.xsd"),
        executable_directory);
    if (resolved.gdal_data.isEmpty()) {
        resolved.gdal_data = DefaultGdalDataPath();
    }
    resolved.proj_data = FindDataPath(
        "PROJ_DATA",
        "PROJ_DATA",
        "PROJ_LIB",
        QStringLiteral("proj"),
        QStringLiteral("proj.db"),
        executable_directory);
    if (resolved.proj_data.isEmpty()) {
        resolved.proj_data = DefaultProjDataPath();
    }

    QStringList missing;
    if (resolved.gdal_data.isEmpty()) {
        missing.append(QStringLiteral("GDAL_DATA"));
    }
    if (resolved.proj_data.isEmpty()) {
        missing.append(QStringLiteral("PROJ_DATA"));
    }
    if (!missing.isEmpty()) {
        return OperationResult::Fail(
            QStringLiteral("GIS data directories not found: %1")
            .arg(missing.join(QStringLiteral(", "))));
    }

    *directories = std::move(resolved);
    return OperationResult::Ok();
}

}  // namespace sampling
