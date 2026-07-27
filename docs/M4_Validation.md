# M4 Vulkan Renderer Validation

## Status

**Complete on `main`.**

Implementation, local validation, branch CI, Windows MSVC automated coverage,
independent committed-code/architecture review, closure-branch CI, manual merge
to `main`, and final `main` CI passed.

## Implemented contracts

- Platform-owned Vulkan surface capability with no renderer-to-GLFW window
  access and no platform-to-renderer dependency.
- Vulkan 1.3 instance/device setup, deterministic device and queue selection,
  dynamic rendering, synchronization2, two frame slots, and per-image
  render-finished semaphores.
- Deterministic swapchain, depth-format, and memory-type policies with
  resize/out-of-date/suboptimal/surface-loss handling.
- Offline GLSL-to-SPIR-V compilation and validation.
- Indexed coloured cube, camera descriptor, depth attachment, and
  synchronization-correct repeated presentation.
- Concrete dedicated GPU allocation and measured prepared-frame CPU/GPU
  allocation counters.
- Exception-safe transactional runtime swapchain recreation: C++ allocation
  failures become controlled fatal renderer results, candidate resources are
  cleaned, and shutdown remains valid and idempotent.
- Private, driver-independent policy seams for complete device suitability and
  ranking, queue/surface/swapchain selection, camera conversion, shader-file
  validation, per-image fence association, and presentation recovery.
- A dedicated Release allocation executable that distinguishes executable-wide
  replacement-new observations from allocations whose immediate caller belongs
  to the project executable, in addition to retaining renderer PMR and GPU
  counters.
- Headless exclusion of the desktop capability and all renderer dependencies.

## Pure policy, unit, and local validation

Validated on Zorin OS/Linux on 2026-07-24.

### GCC Debug

Commands:

```bash
cmake --preset linux-gcc-debug --fresh
cmake --build --preset linux-gcc-debug --parallel
ctest --preset linux-gcc-debug --output-on-failure
```

Result: passed configure/build and 93/93 CTest cases. This includes 20 M4 pure
policy/contract cases with 128 assertions covering the complete reviewed policy
matrix; all M0–M3 regression cases remained green.

### Clang Debug, formatting, and static analysis

Commands:

```bash
cmake --preset linux-clang-debug --fresh
cmake --build --preset linux-clang-debug --parallel
ctest --preset linux-clang-debug --output-on-failure
cmake --build --preset linux-clang-debug --target format-check
cmake --build --preset linux-clang-debug --target tidy
```

Result: passed configure/build, 93/93 CTest cases, format-check, and clang-tidy
over all 42 registered project source files.

### GCC Release

Commands:

```bash
cmake --preset linux-gcc-release --fresh
cmake --build --preset linux-gcc-release --parallel
ctest --preset linux-gcc-release --output-on-failure
```

Result: passed configure/build and 92/92 CTest cases with the repository warning
policy and `-Werror`.

### Headless GCC Debug

Commands:

```bash
cmake --preset linux-gcc-headless-debug --fresh
test ! -d build/linux-gcc-headless-debug/_deps/glfw-src
test ! -d build/linux-gcc-headless-debug/_deps/glm-src
test ! -d build/linux-gcc-headless-debug/_deps/volk-src
test ! -d build/linux-gcc-headless-debug/_deps/vulkan_headers-src
test ! -e build/linux-gcc-headless-debug/core-engine/renderer
cmake --build --preset linux-gcc-headless-debug --parallel
ctest --preset linux-gcc-headless-debug --output-on-failure
```

Result: dependency absence checks passed, followed by a clean build and 69/69
CTest cases. The headless graph contains no desktop capability, GLFW, GLM,
volk, Vulkan-Headers, shaders, renderer, or M4 renderer tests.

## Vulkan integration and client smoke

Mesa lavapipe was selected explicitly with
`VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`.

```bash
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json \
  xvfb-run -a ./build/linux-gcc-debug/tests/arpg_m4_vulkan_integration
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json \
  xvfb-run -a ./build/linux-gcc-debug/apps/arpg-client/arpg_client \
    --smoke-presented-frames=120
```

Integration result:

```text
m4_vulkan_integration device="llvmpipe (LLVM 20.1.8, 256 bits)" api=4211042 shader_failure_verified=true partial_cleanup_verified=true recreation_allocation_failure_verified=true lifetime_balanced=true submitted=120 presented=120 expected_presented=120 validation_enabled=true validation_errors=0 cpu_allocations=1 gpu_allocations=8 passed=true
```

Client result: 120 submitted and presented frames, zero validation errors, one
initial renderer-owned CPU allocation, and eight initial GPU allocations.

The same integration executable was run without an ICD override on the
machine's physical Vulkan device:

```text
m4_vulkan_integration device="AMD Radeon RX 9070 XT (RADV GFX1201)" api=4211042 shader_failure_verified=true partial_cleanup_verified=true recreation_allocation_failure_verified=true lifetime_balanced=true submitted=120 presented=120 expected_presented=120 validation_enabled=true validation_errors=0 cpu_allocations=1 gpu_allocations=8 passed=true
```

The native client also passed 120 submitted/presented frames with zero
validation errors. The integration first verifies that a missing SPIR-V path
fails explicitly with `RendererError::shader_failure` and balances every
observed partially initialized swapchain/image resource. It then exercises the
valid renderer, injects `std::bad_alloc` at the first CPU allocation checkpoint
after `vkCreateSwapchainKHR`, verifies a controlled
`RendererError::resource_failure`, verifies candidate swapchain destruction,
and calls shutdown twice. Created/destroyed swapchains and complete per-image
resource sets are balanced with no double destruction.

The local host does not provide `xdotool`/a test window manager, so automated
resize/minimise/restore was not runnable locally. The Linux CI smoke installs
`xdotool` and Openbox and performs repeated resizes, a minimise/event-wait
interval, restore, and continued presentation under forced lavapipe. That
automation passed in branch CI. An attempted local Xwayland screen capture
returned `X_GetImage BadMatch`; physical presentation and validation passed,
but no automated image capture is claimed.

## Dedicated prepared-frame allocation proof

Command:

```bash
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json \
  xvfb-run -a ./build/linux-gcc-release/tests/arpg_m4_renderer_allocation_tests
```

Output:

```text
m4_renderer_allocation_tests warmup_presentations=120 measured_render_calls=120 presented=120 process_cpp_allocations=0 project_cpp_allocations=0 renderer_pmr_allocations=0 gpu_allocations=0 validation_errors=0 stable_swapchain=true passed=true
```

The standalone executable replaces ordinary, array, sized, and aligned global
new/delete forms. Setup, platform polling, shader loading, and swapchain
creation/recreation occur before measurement. The measured section contains
only 120 calls to `Renderer::render` against a stable prepared swapchain.
`process_cpp_allocations` reports every replacement-new observation;
`project_cpp_allocations` additionally classifies the immediate caller as the
project executable rather than an external module. Both were zero in the
accepted Release run. `renderer_pmr_allocations` is the separate internal PMR
counter; it is retained as supporting evidence rather than being presented as
the complete global-allocation proof. GPU allocation delta and validation-error
delta were also zero.

## Release benchmark

Command:

```bash
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json \
  xvfb-run -a ./build/linux-gcc-release/tests/arpg_m4_renderer_benchmark
```

Output:

```text
m4_renderer_benchmark compiler=gcc-13.3.0 build=Release device="llvmpipe (LLVM 20.1.8, 256 bits)" api=4211042 driver=109056005 surface_format=50 present_mode=1 swapchain_images=4 frame_slots=2 warmup_presentations=120 frames_per_sample=120 samples=9 measured_presentations=1080 expected_presentations=1080 presentations_verified=true median_batch_ns=58442482 p95_batch_ns=162446589 median_ns_per_presented_frame=487020.683 median_presentations_per_second=2053.301 validation_errors=0 measured_cpu_allocations=0 measured_gpu_allocations=0 passed=true
```

The benchmark excludes 120 warm-up presentations, measures nine batches of 120,
and applies no timing threshold. Correctness requires 1,080/1,080 measured
presentations, no validation-error increase, and zero measured renderer-owned
CPU/GPU allocations; all passed.

## GitHub CI, independent review, and merge

[Engine validation run 30100662283](https://github.com/WYUnknown89/Engine/actions/runs/30100662283)
passed all six jobs for reviewed commit
`3a371bfcf7a4232e7428ce408ce25a817a8c7a8a`:

- Ubuntu GCC Debug;
- Linux GLFW Client Smoke, including forced-Lavapipe Vulkan validation and
  repeated resize/minimise/restore automation;
- Ubuntu Clang Debug;
- Ubuntu GCC Release;
- Ubuntu GCC Headless Debug;
- Windows MSVC Debug configure, build, tests, and automated client coverage.

Independent committed-code/architecture re-review passed the final M4
implementation at that commit and closed all implementation findings.

[Closure-branch validation run 30247445023](https://github.com/WYUnknown89/Engine/actions/runs/30247445023)
passed all six jobs for closure commit
`c13cffa992c49ccec39f301dd6afb69ff3c15104`.

M4 was manually merged to `main` by merge commit
`13b29a6d6d1f4d45249520d44432b01e4c33246f`.
[Final main validation run 30252354381](https://github.com/WYUnknown89/Engine/actions/runs/30252354381)
passed all six jobs for that merge commit. M4 is complete.

## Deferred platform validation

**DEFERRED PLATFORM VALIDATION:** Native Windows Vulkan presentation/runtime:
**NOT PERFORMED.** No suitable Windows runtime environment is currently
available. Windows MSVC CI compilation and automated tests passed. This is an
accepted non-blocking deferred platform-validation item, not a failed
implementation gate, and must be performed when a suitable environment becomes
available.

## Repository checks

The complete closure diff was inspected and `git diff --check` passed. The
closure change was documentation-only: README/governance/validation documents
plus the single authorized Windows-validation wording correction in ADR-0012.
Post-merge finalisation was also documentation-only and passed the repository
format and diff checks.

## Final milestone state

M4 implementation, validation, independent review, closure, manual merge, and
final `main` CI are complete. `main` is the known-good M4-complete baseline.

M5 remains not started. Its next permitted activity is planning, followed by
independent architecture review and an approved decision-complete plan before
an M5 branch or implementation may begin.
