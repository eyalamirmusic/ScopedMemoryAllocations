#include "AllocStatus.h"

namespace EA::Allocations
{
namespace
{
thread_local auto canAlloc = true;
} // namespace

bool getAllocStatus()
{ return canAlloc; }

void setAllocStatus(bool canAllocate)
{ canAlloc = canAllocate; }

bool interposersReport()
{ return true; }
} // namespace EA::Allocations
