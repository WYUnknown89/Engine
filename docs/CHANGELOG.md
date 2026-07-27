# Changelog

## M4 – Vulkan Renderer Foundation Complete

### Closure evidence

-   Added the platform-owned Vulkan presentation capability, Vulkan 1.3 dynamic
    renderer, synchronization2, deterministic device/swapchain/memory policy,
    offline shaders, indexed cube, depth, camera data, and concrete GPU
    allocation.
-   Added transactional, exception-safe swapchain recreation, controlled
    surface recovery, and prepared steady-state zero-allocation proof for
    project C++, renderer PMR, and GPU allocations.
-   Added deterministic pure-policy and failure-contract coverage, forced
    Lavapipe and physical Linux RADV integration, Release benchmark evidence,
    and explicit desktop/headless dependency separation.
-   Local GCC/Clang/Release/headless validation, all six GitHub Actions jobs in
    run 30100662283, Linux resize/minimise automation, Windows MSVC automated
    build/test coverage, and independent final implementation/architecture
    review passed.
-   **Deferred platform validation:** native Windows Vulkan
    presentation/runtime validation was not performed because no suitable
    Windows runtime environment is available. It is accepted as non-blocking,
    remains required when a suitable environment becomes available, and
    Windows MSVC CI coverage passed.
-   Closure-branch GitHub Actions run 30247445023 passed all six jobs. M4 was
    manually merged to `main` by merge commit
    `13b29a6d6d1f4d45249520d44432b01e4c33246f`; final `main` run 30252354381
    passed all six jobs, and M4 is complete.
-   M5 has not started and requires planning, independent architecture review,
    and explicit implementation authorization.

## M3 – ECS Foundation Complete

### Completed

-   Added 64-bit generational entities with FIFO reuse and permanent generation
    exhaustion retirement, sparse-set component pools, deterministic
    smallest-pool queries, and ordered explicit deferred structural changes.
-   Added ODR-safe opaque process-local component type identity, test-only
    generation-exhaustion and allocation-failure controls, and prepared
    zero-allocation hot-path validation.
-   Added complete entity, component, query, deferred-command, cross-translation
    unit identity, allocation, and Release benchmark evidence.
-   Local GCC/Clang/Release/headless validation, Linux client smoke, all six
    GitHub Actions jobs in run 30012594722, Windows MSVC build/test/client
    smoke, and independent final implementation/architecture review passed.
-   M3 was merged to `main` by merge commit
    `678c24692cb23a6ad890adca3724750d1696e3fc`; final `main` CI passed and M3 is
    complete.
-   At M3 closure, M4 implementation had not begun and was not authorized.

## M2 – Memory, Logging and Diagnostics Foundation Complete

### Completed

-   Added fixed-capacity, aligned `LinearArena` and `FixedBlockPool` allocator
    foundations with checked arithmetic, controlled failures, and deterministic
    moved-from ownership behavior.
-   Added Debug assertions with Release unevaluated compile-time validation,
    synchronous non-throwing structured logging, and optional
    non-authoritative runtime timing metrics.
-   Added allocator allocation-discipline tests, stress coverage, benchmark,
    and explicit Release allocator CI gates.
-   All required local, GitHub Actions, Windows MSVC, Xvfb smoke, benchmark,
    and independent technical-review gates passed.

## M1 – Platform Layer and Fixed Game Loop Complete

### Completed

-   Implemented the platform abstraction, GLFW desktop lifecycle, fixed 60 Hz
    simulation loop, bounded input handling, render interpolation, and
    headless-compatible runtime boundary.
-   Added bounded catch-up, overflow, timing, lifecycle, input-transition, and
    allocation-discipline coverage.
-   Added milestone-neutral CI including Linux headless and GLFW/Xvfb smoke
    gates plus Windows client smoke.
-   All required local, CI, smoke, manual Zorin OS lifecycle, and independent
    technical-review gates passed.

## M0 – Repository Bootstrap Complete

### Completed

-   Reproducible CMake bootstrap, pinned dependency contracts, target
    boundaries, and CTest integration established.
-   Linux GCC Debug, Linux Clang Debug, Linux GCC Release, formatting, and
    static-analysis validation passed.
-   GitHub Actions Ubuntu GCC Debug, Ubuntu Clang Debug, and Windows MSVC
    Debug jobs passed; Windows completed configure, build, and 4/4 CTest cases.
-   Independent technical review approved the M0 implementation.

## Unreleased

### Added

-   Master implementation specification.
-   Pre-implementation audit.
-   M0 CMake bootstrap, dependency contracts, target boundaries, and tests.
-   Contributor and agent workflow guidance.

### Changed

-   Corrected the canonical specification version to v1.1.
-   Accepted the M0 architecture decisions from the pre-implementation audit.

### Fixed

### Removed
