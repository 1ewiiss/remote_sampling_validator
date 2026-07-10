#ifndef SRC_CORE_ENVIRONMENT_CHECKER_H_
#define SRC_CORE_ENVIRONMENT_CHECKER_H_

#include <QString>

namespace sampling {

struct EnvironmentCheckResult {
    bool ok = false;
    QString message;
};

class EnvironmentChecker {
public:
    static EnvironmentCheckResult Run();
};

}  // namespace sampling

#endif  // SRC_CORE_ENVIRONMENT_CHECKER_H_

