#ifndef SRC_CORE_ACCURACY_CALCULATOR_H_
#define SRC_CORE_ACCURACY_CALCULATOR_H_

#include <QVector>

#include "core_types.h"

namespace sampling {

class AccuracyCalculator {
public:
    static OperationResult Calculate(
        const QVector<Sample>& samples,
        AccuracyReport* report);
};

}  // namespace sampling

#endif  // SRC_CORE_ACCURACY_CALCULATOR_H_
