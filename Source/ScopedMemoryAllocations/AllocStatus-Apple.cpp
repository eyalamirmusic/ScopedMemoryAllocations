#include "AllocStatus.h"
#include "Allocations.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <dlfcn.h>
#include <pthread.h>

// System libraries bind straight to libsystem_malloc, so the definitions in
// Malloc.cpp never see their calls. libmalloc reports every call it serves to
// its malloc_logger instead, whichever image made it.
namespace EA::Allocations
{
namespace
{
// malloc_logger_t and its event types, from libmalloc's stack_logging.h, which
// the SDK does not ship.
using MallocLogger = void (*)(std::uint32_t type,
                              std::uintptr_t arg1,
                              std::uintptr_t arg2,
                              std::uintptr_t arg3,
                              std::uintptr_t result,
                              std::uint32_t framesToSkip);

constexpr auto allocEvent = std::uint32_t {2};
constexpr auto deallocEvent = std::uint32_t {4};
constexpr auto vmAllocateEvent = std::uint32_t {16};
constexpr auto vmDeallocateEvent = std::uint32_t {32};

constinit auto previousLogger = std::atomic<MallocLogger> {nullptr};
constinit auto observingMalloc = std::atomic<bool> {false};

pthread_key_t createKey()
{
    auto key = pthread_key_t {};

    if (pthread_key_create(&key, nullptr) != 0)
        std::abort();

    return key;
}

// Not a thread_local: a thread's first access to one allocates, which from
// inside the logger would recurse. A thread that never set this reads null.
pthread_key_t getBannedKey()
{
    static const auto key = createKey();
    return key;
}

bool isZoneEvent(std::uint32_t type)
{
    return (type & (allocEvent | deallocEvent)) != 0
           && (type & (vmAllocateEvent | vmDeallocateEvent)) == 0;
}

void reportZoneEvent(std::uint32_t type,
                     std::uintptr_t arg1,
                     std::uintptr_t arg2,
                     std::uintptr_t arg3,
                     std::uintptr_t result,
                     std::uint32_t framesToSkip)
{
    // One more frame to skip: this one.
    if (auto previous = previousLogger.load())
        previous(type, arg1, arg2, arg3, result, framesToSkip + 1);

    if (isZoneEvent(type) && !getAllocStatus())
        onAllocationViolation();
}

// Chains to the logger already there (MallocStackLogging and Instruments
// install one), and puts it back when the image holding this code goes away.
struct LoggerInstallation
{
    LoggerInstallation()
        : slot((MallocLogger*) dlsym(RTLD_DEFAULT, "malloc_logger"))
    {
        if (slot == nullptr)
            return;

        // The logger reads the key on every thread as soon as it is in place.
        getBannedKey();

        auto current = __atomic_load_n(slot, __ATOMIC_ACQUIRE);

        do
            previousLogger = current;
        while (!replaceLogger(current, reportZoneEvent));

        observingMalloc = true;
    }

    ~LoggerInstallation()
    {
        auto expected = MallocLogger {reportZoneEvent};

        if (observingMalloc && replaceLogger(expected, previousLogger))
            observingMalloc = false;
    }

    LoggerInstallation(const LoggerInstallation&) = delete;
    LoggerInstallation& operator=(const LoggerInstallation&) = delete;

private:
    bool replaceLogger(MallocLogger& expected, MallocLogger replacement)
    {
        return __atomic_compare_exchange_n(
            slot, &expected, replacement, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }

    MallocLogger* slot;
};

bool ensureLoggerInstalled()
{
    static const auto installation = LoggerInstallation();
    return true;
}

// At load, so that the first ban doesn't pay for it on a real-time thread.
const auto installedAtLoad = ensureLoggerInstalled();
} // namespace

bool getAllocStatus()
{ return pthread_getspecific(getBannedKey()) == nullptr; }

void setAllocStatus(bool canAllocate)
{
    static constexpr auto banned = char {};

    // A ban from another static initialiser can come before installedAtLoad.
    if (!canAllocate)
        ensureLoggerInstalled();

    pthread_setspecific(getBannedKey(), canAllocate ? nullptr : &banned);
}

bool interposersReport()
{ return !observingMalloc; }
} // namespace EA::Allocations
