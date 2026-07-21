#ifndef SRC_CORE_STRATA_LAYER_H_
#define SRC_CORE_STRATA_LAYER_H_

#include <vector>

#include <ogrsf_frmts.h>

#include <QString>

#include "core_types.h"

namespace sampling {

class StrataLayer {
public:
    StrataLayer() = default;
    ~StrataLayer();

    StrataLayer(const StrataLayer&) = delete;
    StrataLayer& operator=(const StrataLayer&) = delete;

    OperationResult Open(
        const QString& file_path,
        const QString& id_field,
        const QString& target_projection_wkt);
    QString FindStratumId(double x, double y) const;
    bool IsOpen() const;
    void Close();

private:
    struct Stratum {
        QString id;
        OGRGeometry* geometry = nullptr;
    };

    static void DestroyStrata(std::vector<Stratum>* strata);

    std::vector<Stratum> strata_;
};

}  // namespace sampling

#endif  // SRC_CORE_STRATA_LAYER_H_
