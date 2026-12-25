include(FetchContent)
FetchContent_Declare(
        NanoTest
        GIT_REPOSITORY https://github.com/eyalamirmusic/NanoTest.git
        GIT_TAG main
)
FetchContent_MakeAvailable(NanoTest)

set(platformTests)

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(platformTests Tests-Linux.cpp)
elseif (APPLE)
    set(platformTests Tests-Apple.cpp)
endif ()

nano_add_executable(ScopedAllocationsTests
        SOURCES Tests.cpp ${platformTests}
        TARGETS AllocationsChecker)

if (APPLE)
    target_link_libraries(ScopedAllocationsTests PRIVATE "-framework CoreFoundation")
endif ()
