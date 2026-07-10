#include "environment_checker.h"

#include <cmath>

#include <gdal_priv.h>
#include <ogr_api.h>
#include <proj.h>

#include <QLibraryInfo>
#include <QStringList>

namespace sampling {
namespace {

bool HasDriver(const char* driver_name) {
    return GetGDALDriverManager()->GetDriverByName(driver_name) != nullptr;
}

bool CanTransformWithProj(QString* error_message) {
    PJ_CONTEXT* context = proj_context_create();
    if (context == nullptr) {
        *error_message = "PROJ context creation failed";
        return false;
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

