#ifndef SRC_CORE_ATOMIC_OUTPUT_H_
#define SRC_CORE_ATOMIC_OUTPUT_H_

#include <QString>
#include <QStringList>

#include "core_types.h"

namespace sampling {

// Only known dataset components can participate in replacement or rollback.
QStringList ShapefilePaths(const QString& path);

// Owns a temporary output in the destination directory and publishes it only
// after validation succeeds. Shapefile mode treats recognized components
// as one transaction so callers never observe a partially replaced dataset.
/**
 * @brief Owns a temporary output and publishes it transactionally.
 *
 * For Shapefiles, the transaction covers the complete sidecar set. Commit backs
 * up an existing destination, installs every new component, and rolls back on
 * failure. Cancel and destruction remove temporary artifacts.
 */
class AtomicOutput {
public:
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    AtomicOutput() = default;
    /**
     * @brief Releases resources owned by this instance.
     */
    ~AtomicOutput();

    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    AtomicOutput(const AtomicOutput&) = delete;
    /**
     * @brief Transfers or disables assignment according to the declared ownership contract.
     */
    AtomicOutput& operator=(const AtomicOutput&) = delete;

    /**
     * @brief Creates and connects the requested state user-interface elements.
     */
    static OperationResult Create(
        const QString& final_path,
        bool shapefile_set,
        AtomicOutput* output);

    /**
     * @brief Provides the temporary_path interface contract.
     */
    QString temporary_path() const;
    /**
     * @brief Atomically publishes the temporary output at its final destination.
     */
    OperationResult Commit();
    /**
     * @brief Requests cancellation of requested state at the next safe observation point.
     */
    void Cancel();

private:
    QString final_path_;
    QString temporary_path_;
    bool shapefile_set_ = false;
    bool active_ = false;
};

}  // namespace sampling

#endif  // SRC_CORE_ATOMIC_OUTPUT_H_
