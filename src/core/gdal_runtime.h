#ifndef SRC_CORE_GDAL_RUNTIME_H_
#define SRC_CORE_GDAL_RUNTIME_H_

#include <mutex>

#include <gdal_priv.h>

namespace sampling {

// Registers GDAL and OGR drivers exactly once for the process. Every core
// entry point calls this helper before using GDAL so legacy direct callers
// remain valid while concurrent batch workers avoid global re-registration.
inline void EnsureGdalInitialized() {
    static std::once_flag registration;
    std::call_once(registration, []() { GDALAllRegister(); });
}

}  // namespace sampling

#endif  // SRC_CORE_GDAL_RUNTIME_H_
