#include "Allocations.h"
#include "AllocStatus.h"

#include <cassert>
#include <utility>

namespace EA::Allocations
{

ViolationHandler defaultHandler()
{
    return []
    {
        assert(
            false
            && "Disallowed allocation while EA::Allocations::ScopedSetter was active");
    };
}

ViolationHandler& getHandler()
{
    static auto handler = defaultHandler();
    return handler;
}

bool isAllowedToAllocate()
{ return getAllocStatus(); }

void setAllowedToAllocate(bool canAllocate)
{ setAllocStatus(canAllocate); }

void setViolationHandler(ViolationHandler handler)
{ getHandler() = handler ? std::move(handler) : defaultHandler(); }

void onAllocationViolation()
{
    const auto previous = getAllocStatus();
    setAllocStatus(true);
    getHandler()();
    setAllocStatus(previous);
}

ScopedSetter::ScopedSetter()
    : previous(getAllocStatus())
{ setAllowedToAllocate(false); }

ScopedSetter::~ScopedSetter()
{ setAllowedToAllocate(previous); }
} // namespace EA::Allocations
