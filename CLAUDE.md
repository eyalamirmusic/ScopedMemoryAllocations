# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Build & test

CMake (C++20) project.

```sh
cmake -G Ninja -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
./build/Examples/Example          # intentionally aborts on the "audio thread"
```

Tests live in `Tests/` and use [NanoTest](https://github.com/eyalamirmusic/NanoTest), pulled in via `FetchContent`. Each `nano::test(...)` is registered as its own CTest entry, so a single test can be run with `./build/Tests/ScopedAllocationsTests --test "name"` or `ctest --test-dir build -R "name"`.

The tests cover the flag/RAII/thread-local mechanics, that the interposed allocators forward correctly when allocation is allowed, and the violation-handler hook (banned `malloc`/`new` route through an installed `std::function`). `Tests-Linux.cpp` and `Tests-Apple.cpp` add what is specific to those platforms. The default-handler assert path is left to `Examples/Main.cpp`, since asserting would abort the test binary.

`Examples/` and `Tests/` are only added when this is the top-level CMake project (`PROJECT_IS_TOP_LEVEL`) **and** the `SCOPED_ALLOCATIONS_TEST` option is ON (default). Consumers that pull this in via `add_subdirectory` / `FetchContent` and want the no-op stub set `SCOPED_ALLOCATIONS_TEST=OFF`; in that mode they get only the `AllocationsChecker` library and won't trigger the NanoTest fetch. The top-level `CMakeLists.txt` forces `SCOPED_ALLOCATIONS_TEST=OFF` whenever `WIN32` is true, so Windows builds skip Examples/Tests entirely (their sources reference POSIX-only calls like `posix_memalign`) and only build the API-only stub library.

CI lives in `.github/workflows/ci.yml` and runs Ninja-driven builds across macOS Universal (arm64+x86_64, deployment target 10.13), iOS (arm64 cross-compile), Linux GCC, Linux Clang, Windows Clang, and Windows MSVC. Tests run on macOS and Linux only — Windows configures with `SCOPED_ALLOCATIONS_TEST` forced off, so no test target is generated there.

Code style is enforced by `_clang-format` and `.clang-tidy` at the repo root — apply `clang-format` to any new/edited source.

Variable declarations in this codebase follow the "almost always auto" style: `auto var = Type()` (or `auto var = expr;` when the right-hand side already carries the type). Use `auto*` for pointer locals, and prefer `auto x = Type{value}` over `Type x = value` / `Type x(value)`. This applies to library, test, and example code; file-scope `extern "C"` function-pointer declarations in `Malloc.cpp` are an exception (`auto` would just push the signature into a `static_cast`).

## Architecture

The library is a thread-scoped allocation guard for real-time threads (the canonical use case is an audio callback that must not allocate). It is intentionally tiny: three shared `.cpp` files, per-platform ones beside them (`Malloc-*.cpp`, `AllocStatus-*.cpp`) and one public header in `Source/ScopedMemoryAllocations/`, exposed as the CMake INTERFACE target `AllocationsChecker`.

The mechanism has three layers, and changes usually need to keep all three consistent:

1. **Per-thread allow flag (`Allocations.{h,cpp}`).** Accessed via `getAllocStatus()`/`setAllocStatus()`, declared in `AllocStatus.h`: a `thread_local bool` in `AllocStatus-Default.cpp`, pthread thread-specific data in `AllocStatus-Apple.cpp` (see "Apple platforms"). `EA::Allocations::ScopedSetter` is RAII over this flag — constructing it on a thread bans allocations until it goes out of scope. Because the flag is per-thread, banning on the audio thread does not affect the message thread (see `Examples/Main.cpp`).

2. **libc interposition (`Malloc.cpp`).** Defines `extern "C"` `malloc`/`calloc`/`realloc`/`free`/`posix_memalign` that look up the real functions lazily, the first time each runs, and call `EA::Allocations::onAllocationViolation()` if the flag is currently `false` before forwarding. The lookups are per platform, declared in `Malloc.h`: `Malloc-Default.cpp` (macOS and other non-Linux POSIX) resolves them with `dlsym(RTLD_NEXT, ...)`; `Malloc-Linux.cpp` binds them to glibc's exported `__libc_malloc`/`__libc_calloc`/`__libc_realloc`/`__libc_free`, with `posix_memalign` built over `__libc_memalign`, since glibc exports no `__libc_posix_memalign`. Never call `dlsym` from the interposers on glibc: its `_dlerror_run` frees a pending dlerror string before clearing it, so a lookup inside that `free` frees the string a second time.

3. **Global `new`/`delete` (`Operators.cpp`).** Routes `operator new`/`operator new[]`/`operator delete`/`operator delete[]` through the interposed `malloc`/`free`, so the same assert fires for C++ allocations.

**Apple platforms (`AllocStatus-Apple.cpp`).** Two-level namespaces bind system libraries straight to libsystem_malloc, so layer 2 only sees the calls of the image it is linked into. macOS and iOS therefore report from a callback installed as libmalloc's `malloc_logger`, which every zone allocation and deallocation in the process reaches. Rules to keep:

- One reporter per call: while the callback is installed `interposersReport()` is `false` and the definitions in `Malloc.cpp` only forward. If `malloc_logger` can't be found they report, as on other platforms.
- The callback runs inside `malloc` on every thread, so it must not touch a `thread_local`: a thread's first access allocates, which recurses. Hence the pthread key.
- It is installed at load, or by the first ban if that comes earlier, chains to the logger already there (`MallocStackLogging`, Instruments), and is removed when its image is unloaded. A logger installed later that doesn't chain to it hides violations.
- It reports an allocation after it happened; the interposers report before forwarding. `free(nullptr)` reaches no zone, so it is not reported.

**Disabling interposition.** The whole bodies of `Malloc.cpp` and `Operators.cpp` are wrapped in `#ifdef EA_SCOPED_ALLOCATIONS_TEST`. CMake defines that macro on the `AllocationsChecker` interface target — and links `dl` — only when the `SCOPED_ALLOCATIONS_TEST` option is `ON`. The top-level `CMakeLists.txt` forces the option `OFF` for `WIN32` (since `dlfcn.h`/`RTLD_NEXT` aren't available there), so Windows always falls into the stub mode. In stub mode the library is API-compatible — `ScopedSetter`, `setViolationHandler`, etc. still compile and run — but no allocations are intercepted. `Allocations.cpp` always compiles unchanged, with `AllocStatus-Default.cpp` for its flag in stub mode on every platform.

**Violation hook.** `setViolationHandler(std::function<void()>)` overrides what happens on a banned allocation; passing an empty handler restores the default (an `assert`). Tests use this to record violations instead of aborting. `onAllocationViolation()` saves the current allow-flag, flips it to `true` for the duration of the handler call (so the handler can log/record without re-tripping itself), then restores it — so the call is transparent whether triggered from a banned allocation site or invoked directly.

Two non-obvious constraints:

- The library used to avoid all STL headers in its implementation (see commit `831f0c5`); `<functional>` was added for the violation hook, but the rest of the implementation should still stay lean (`<cstdlib>`, `<dlfcn.h>`, `<cassert>`, `<utility>`, `<new>`). Do not introduce STL containers/streams — they could allocate during the very init paths this library hooks.
- Out of the box, the only failure mode is the default handler's `assert`, which compiles out under `NDEBUG`. Anyone needing release-time enforcement should install a handler that traps unconditionally.
