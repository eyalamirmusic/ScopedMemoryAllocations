#include <NanoTest/NanoTest.h>
#include <ScopedMemoryAllocations/Allocations.h>

#include <CoreFoundation/CoreFoundation.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <thread>

namespace
{
using namespace nano;

using MallocLogger = void (*)(std::uint32_t type,
                              std::uintptr_t arg1,
                              std::uintptr_t arg2,
                              std::uintptr_t arg3,
                              std::uintptr_t result,
                              std::uint32_t framesToSkip);

MallocLogger& systemLogger()
{
    static auto* slot = (MallocLogger*) dlsym(RTLD_DEFAULT, "malloc_logger");
    return *slot;
}

auto earlierLoggerCalls = std::atomic<int> {0};
auto loggerBeforeEarlier = MallocLogger {nullptr};

void earlierLogger(std::uint32_t type,
                   std::uintptr_t arg1,
                   std::uintptr_t arg2,
                   std::uintptr_t arg3,
                   std::uintptr_t result,
                   std::uint32_t framesToSkip)
{
    ++earlierLoggerCalls;

    if (loggerBeforeEarlier != nullptr)
        loggerBeforeEarlier(type, arg1, arg2, arg3, result, framesToSkip);
}

// Runs before the library's own static initialisers: the test's sources are
// linked ahead of the ones AllocationsChecker adds.
const auto earlierLoggerInstalled = []
{
    loggerBeforeEarlier = systemLogger();
    systemLogger() = earlierLogger;
    return true;
}();

// Volatile, here and below, so that an optimised build keeps the allocations.
void* volatile escaped = nullptr;

// One allocation and one deallocation, the first inside libsystem_c.
void copyAndFree()
{
    auto* volatile copy = strdup("copied");
    std::free(copy);
}

template <typename Func>
int countViolations(Func&& func)
{
    auto fired = 0;
    EA::Allocations::setViolationHandler([&] { ++fired; });
    {
        auto setter = EA::Allocations::ScopedSetter();
        func();
    }
    EA::Allocations::setViolationHandler({});

    return fired;
}

auto systemLibraryAllocationIsCaught =
    test("An allocation inside a system library is caught") = []
{
    const auto fired = countViolations([] { escaped = strdup("banned"); });
    std::free(escaped);

    check(fired == 1);
};

auto frameworkAllocationIsCaught =
    test("An allocation inside a framework is caught") = []
{
    auto array = CFMutableArrayRef {nullptr};
    const auto created =
        countViolations([&] { array = CFArrayCreateMutable(nullptr, 0, nullptr); });
    const auto released = countViolations([&] { CFRelease(array); });

    check(created > 0);
    check(released > 0);
};

auto directCallsCountOnce =
    test("Direct malloc-family calls each count exactly once") = []
{
    check(countViolations([] { escaped = std::malloc(8); }) == 1);
    check(countViolations([] { escaped = std::realloc(escaped, 4096); }) == 1);
    check(countViolations([] { std::free(escaped); }) == 1);

    check(countViolations([] { escaped = std::calloc(4, 8); }) == 1);
    check(countViolations([] { std::free(escaped); }) == 1);
};

auto freeingNullIsNoViolation = test("free(nullptr) is not a violation") = []
{
    escaped = nullptr;
    check(countViolations([] { std::free(escaped); }) == 0);
};

auto directOperatorsCountOnce =
    test("Direct new and delete each count exactly once") = []
{
    check(countViolations([] { escaped = ::operator new(8); }) == 1);
    check(countViolations([] { ::operator delete(escaped); }) == 1);

    check(countViolations([] { escaped = new int[64]; }) == 1);
    check(countViolations([] { delete[] static_cast<int*>(escaped); }) == 1);
};

auto untouchedThreadMayAllocate =
    test("A thread new to the library allocates while another is banned") = []
{
    auto start = std::atomic<bool> {false};
    auto done = std::atomic<bool> {false};
    auto allocated = true;

    auto worker = std::thread(
        [&]
        {
            while (!start)
                std::this_thread::yield();

            for (auto i = 0; i < 100000; ++i)
            {
                auto* volatile copy = strdup("allowed");
                auto* volatile block = std::malloc(16 + i % 4096);
                allocated = allocated && copy != nullptr && block != nullptr;
                std::free(block);
                std::free(copy);
            }

            done = true;
        });

    const auto fired = countViolations(
        [&]
        {
            start = true;

            while (!done)
                std::this_thread::yield();
        });

    worker.join();

    check(allocated);
    check(fired == 0);
};

auto simultaneousBansAreIndependent =
    test("Threads banned at once each see their own violations") = []
{
    thread_local auto firedHere = 0;
    EA::Allocations::setViolationHandler([] { ++firedHere; });

    auto banned = std::atomic<int> {0};
    auto finished = std::atomic<int> {0};

    auto meetOther = [](std::atomic<int>& arrived)
    {
        ++arrived;

        while (arrived < 2)
            std::this_thread::yield();
    };

    auto copyRepeatedly = [&](int copies, int& fired)
    {
        {
            auto setter = EA::Allocations::ScopedSetter();
            meetOther(banned);

            for (auto i = 0; i < copies; ++i)
                copyAndFree();

            meetOther(finished);
        }

        fired = firedHere;
    };

    auto firstFired = 0;
    auto secondFired = 0;
    auto first = std::thread([&] { copyRepeatedly(1000, firstFired); });
    auto second = std::thread([&] { copyRepeatedly(300, secondFired); });
    first.join();
    second.join();

    EA::Allocations::setViolationHandler({});
    check(firstFired == 2000);
    check(secondFired == 600);
};

auto handlerMayAllocateInSystemLibrary =
    test("Handler can allocate inside a system library") = []
{
    auto fired = 0;
    EA::Allocations::setViolationHandler(
        [&]
        {
            ++fired;
            copyAndFree();
        });

    {
        auto setter = EA::Allocations::ScopedSetter();
        copyAndFree();
    }

    EA::Allocations::setViolationHandler({});
    check(fired == 2);
};

auto earlierLoggerIsStillCalled =
    test("A malloc_logger installed before the library's is still called") = []
{
    const auto callsBefore = earlierLoggerCalls.load();
    escaped = std::malloc(8);
    std::free(escaped);

    check(earlierLoggerInstalled);
    check(systemLogger() != earlierLogger);
    check(earlierLoggerCalls >= callsBefore + 2);
};
} // namespace
