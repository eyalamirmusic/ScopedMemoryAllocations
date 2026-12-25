#pragma once

namespace EA::Allocations
{
// The per-thread flag that says whether this thread may allocate, and who
// reports a banned call (per-platform TU).
bool getAllocStatus();
void setAllocStatus(bool canAllocate);

// Whether the allocators defined in Malloc.cpp report violations themselves.
// False while the platform observes the real allocator instead, which sees the
// calls they forward too.
bool interposersReport();
} // namespace EA::Allocations
