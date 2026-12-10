#pragma once
#include "diagnostics.h"
// The predicate waits every engine stall ends in. Its report lived in
// predicate_waits.cpp, which this tree does not have, so a diagnostics build
// failed to link; until it returns the report is a no-op in every build.
namespace engine
{
    inline void ReportPredicateWaits() {}
}
