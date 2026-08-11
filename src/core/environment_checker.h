#ifndef SRC_CORE_ENVIRONMENT_CHECKER_H_
#define SRC_CORE_ENVIRONMENT_CHECKER_H_

#include "core_types.h"

#include <QString>

namespace sampling {

struct EnvironmentCheckResult {
    bool ok = false;
    QString message;
};

// Resolved GDAL and PROJ resource directories. Each path points to the
// directory containing the library marker file, not to the marker itself.
struct GisDataDirectories {
    QString gdal_data;
    QString proj_data;
};

class EnvironmentChecker {
public:
    // Resolves runtime GIS resource directories in deterministic order:
    // explicit configuration, executable-adjacent deployment, local vcpkg
    // layouts, then library defaults. No process configuration is changed.
    /**
     * @brief Resolves data directories using the documented compatibility rules.
     */
    static OperationResult ResolveDataDirectories(
        const QString& executable_directory,
        GisDataDirectories* directories);

    // Configures the current process and verifies required GDAL drivers plus
    // a real EPSG:4326 to EPSG:3857 PROJ transformation.
    /**
     * @brief Executes the complete operation and reports cancellation and progress to the caller.
     */
    static EnvironmentCheckResult Run();
};

}  // namespace sampling

#endif  // SRC_CORE_ENVIRONMENT_CHECKER_H_

