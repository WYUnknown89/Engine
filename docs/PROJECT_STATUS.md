# Project Status

## Current Milestone

**M5 – Asset Pipeline**

## Status

**Implementation in progress / Windows CI correction pending verification**

M0 through M4 are complete. M5 implementation is underway on the approved
`m5-asset-pipeline` branch. The published branch is seven commits ahead of
`origin/main` at `38f77fac304c1cddbf0beee6f0ada7ed83e9458f`. GitHub Actions run
[31186514080](https://github.com/WYUnknown89/Engine/actions/runs/31186514080)
passed all five Linux jobs and the Windows MSVC configure/build, then passed
111/113 Windows tests. The two failures exposed a non-portable case-collision
fixture and eager successful-result error storage. Both narrow corrections are
validated locally and are not yet pushed, so Windows CI confirmation remains
open. M5 is not complete.

## Current Branch

`m5-asset-pipeline`

## Repository

`WYUnknown89/Engine`

## Latest Validation Checkpoints

- `38f77fac304c1cddbf0beee6f0ada7ed83e9458f` – current published M5 branch
  tip; all five Linux jobs and the Windows MSVC build passed in run 31186514080,
  while two Windows tests exposed portability defects now corrected locally.
- `283d5bca748eaf73d7b42d66fba763272fa5881f` – M4 finalization on `main`,
  following the M4 merge; the M4-complete baseline passed final
  [Engine validation run 30252354381](https://github.com/WYUnknown89/Engine/actions/runs/30252354381).
- `c13cffa992c49ccec39f301dd6afb69ff3c15104` – M4 closure documentation;
  [closure-branch validation run 30247445023](https://github.com/WYUnknown89/Engine/actions/runs/30247445023)
  passed all six jobs.
- `3a371bfcf7a4232e7428ce408ce25a817a8c7a8a` – independently approved M4
  implementation.

## Validation Status

### M1 local validation

- GCC Debug: passed, 25/25 tests (14 unit, 11 integration)
- Clang Debug: passed, 25/25 tests (14 unit, 11 integration)
- GCC Release: passed, 25/25 tests (14 unit, 11 integration)
- GCC Headless Debug: passed, 21/21 tests (11 unit, 10 integration)
- `format-check`: passed after applying the repository clang-format profile to
  every project-owned file in the target, including new files
- `tidy`: passed for 14 project source files
- Linux GLFW/Xvfb smoke: passed for 5 Debug ticks
- Active-display Release 600-tick timing: passed in 10.01 seconds with zero
  discarded backlog (within the 9.8–10.2 second tolerance); the Xvfb timing
  run is retained only as smoke evidence
- Xvfb repeated-resize and synthetic quick Escape press/release checks: passed
- GitHub Actions/Windows MSVC build, test, and smoke: passed
- Final Zorin OS window-manager minimize/restore lifecycle validation: passed;
  minimized process state was `S` with repeated 0.0% CPU samples
- Independent Technical Review Board: passed

### Local Linux

- M2 GCC Debug: passed, 43/43 CTest cases (31 unit, 12 integration)
- M2 Clang Debug: passed, 43/43 CTest cases (31 unit, 12 integration)
- M2 GCC Release: passed, 42/42 CTest cases (30 unit, 12 integration)
- M2 GCC Headless Debug: passed, 39/39 CTest cases (28 unit, 11 integration)
- M2 `format-check`, `tidy`, and `git diff --check`: passed
- M2 GCC Release allocator stress: passed; benchmark observed and recorded in
  `docs/M2_Validation.md`
- M2 Linux GLFW/Xvfb bounded smoke: passed, five ticks and zero discarded
  backlog

### M3 local validation

- GCC Debug: passed, 73/73 CTest cases
- Clang Debug: passed, 73/73 CTest cases
- GCC Release: passed, 72/72 CTest cases
- GCC Headless Debug: passed, 69/69 CTest cases
- `format-check`, `tidy`, and `git diff --check`: passed
- Dedicated prepared-hot-path allocation test: passed with zero measured
  allocations and transactional sparse-growth failure recovery
- Release benchmark: expected 5,400,000 visits and deterministic checksum
  verified; full timing evidence is recorded in `docs/M3_Validation.md`
- Linux GLFW/Xvfb bounded smoke: passed, five ticks and zero discarded backlog

### M4 local validation

- GCC Debug: passed, 93/93 CTest cases
- Clang Debug: passed, 93/93 CTest cases
- GCC Release: passed, 92/92 CTest cases under `-Werror`
- GCC Headless Debug: passed, 69/69 CTest cases; renderer/Vulkan dependencies
  remained absent
- M4 policy suite: passed, 20 test cases and 128 assertions
- `format-check`, `tidy` across 42 registered source files, and
  `git diff --check`: passed
- Dedicated prepared-frame allocation executable: passed with zero observed
  process/project C++ allocations, renderer PMR allocations, and GPU
  allocations
- Release benchmark: verified 1,080/1,080 measured presentations, zero
  validation errors, and zero measured renderer CPU/GPU allocations; timing is
  evidence only
- Forced Lavapipe integration/client smoke and physical Linux RADV integration:
  passed with 120/120 presentations and zero validation errors

### M5 current local validation

- Focused failure-contract suite: passed, 7/7 tests; complete M5 suite passed
  23/23 tests
- Prepared cached-access proof: `operations=300000 allocations=0 io_reads=0`
  with `checksum=22500000`
- GCC Debug: fresh configured and built with at most two jobs; passed 116/116 CTest
  cases
- Clang Debug: fresh configured and built with at most two jobs; passed 116/116 CTest
  cases
- GCC Release: fresh configured and built with at most two jobs; passed 115/115
  CTest cases
- GCC Headless Debug: fresh configured and built with at most two jobs; passed
  72/72 CTest cases
- `format-check`, `tidy`, and `git diff --check`: passed; the latest single tidy
  process peaked at approximately 358 MiB observed RSS
- Windows MSVC tests have not been rerun locally because no suitable MSVC
  environment is available; GitHub Actions verification is required after the
  local commit is pushed

### GitHub Actions

- Ubuntu GCC Debug: passed
- Ubuntu Clang Debug: passed
- Windows MSVC Debug: passed configure, build, and 4/4 CTest cases
- Final workflow: [M0 validation #29833829404](https://github.com/WYUnknown89/Engine/actions/runs/29833829404)

### M5 current branch validation

- [Engine validation run 31186514080](https://github.com/WYUnknown89/Engine/actions/runs/31186514080)
  passed Ubuntu GCC Debug, Ubuntu Clang Debug with format/tidy, Ubuntu GCC
  Release, Ubuntu GCC Headless Debug, and Linux GLFW Client Smoke
- Windows MSVC Debug configured and built successfully, then passed 111/113
  CTest cases
- `M5 discovery rejects case collisions and orphan metadata deterministically`
  failed because the case-insensitive filesystem could not create two distinct
  `proof.png`/`Proof.png` source files
- `M5 prepared asset access allocates and reads nothing` reported
  `operations=300000 allocations=100000 io_reads=0`; successful cached loads
  eagerly constructed an otherwise-unused `AssetError` containing a string
- Local collision coverage now passes synthetic candidate aliases through the
  same internal validator used by discovery, and orphan metadata uses a
  platform-valid filesystem fixture
- Local `AssetResult<T>` and `AssetResult<void>` success storage now leaves the
  optional error state disengaged; failure code and message behavior is retained

### M3 final validation

- [Engine validation run 30012594722](https://github.com/WYUnknown89/Engine/actions/runs/30012594722):
  passed Ubuntu GCC Debug, Ubuntu Clang Debug, Ubuntu GCC Release, Ubuntu GCC
  Headless Debug, Linux GLFW Client Smoke, and Windows MSVC Debug
- Windows MSVC Debug: passed configure, build, CTest, and bounded client smoke
- Independent final committed-code/architecture review: passed for commit
  `31cc4d54480af261685766c3ecd4385f3d5c2ef5`
- Closure-branch
  [Engine validation run 30014140525](https://github.com/WYUnknown89/Engine/actions/runs/30014140525):
  passed all six jobs for commit
  `96b240890f99d318b4fabc1aafbc5d830abf822c`
- M3 was manually merged to `main` by merge commit
  `678c24692cb23a6ad890adca3724750d1696e3fc`
- Final `main`
  [Engine validation run 30014888615](https://github.com/WYUnknown89/Engine/actions/runs/30014888615):
  passed all six jobs

### M4 final implementation validation

- [Engine validation run 30100662283](https://github.com/WYUnknown89/Engine/actions/runs/30100662283):
  passed Ubuntu GCC Debug, Linux GLFW Client Smoke with forced-Lavapipe
  validation and resize/minimise automation, Ubuntu Clang Debug, Ubuntu GCC
  Release, Ubuntu GCC Headless Debug, and Windows MSVC Debug
- Independent final committed-code/architecture re-review: passed for commit
  `3a371bfcf7a4232e7428ce408ce25a817a8c7a8a`
- Closure-branch
  [Engine validation run 30247445023](https://github.com/WYUnknown89/Engine/actions/runs/30247445023):
  passed all six jobs for commit
  `c13cffa992c49ccec39f301dd6afb69ff3c15104`
- M4 was manually merged to `main` by merge commit
  `13b29a6d6d1f4d45249520d44432b01e4c33246f`
- Final `main`
  [Engine validation run 30252354381](https://github.com/WYUnknown89/Engine/actions/runs/30252354381):
  passed all six jobs
- **Deferred platform validation:** native Windows Vulkan presentation/runtime
  validation was **NOT PERFORMED** because no suitable Windows runtime
  environment is available. It is accepted as non-blocking, must be performed
  when a suitable environment becomes available, and Windows MSVC compilation
  and automated tests passed

### M2 final validation

- Corrected GitHub Actions matrix: passed, including Linux GCC Debug, Linux
  Clang Debug with format/tidy, Linux GCC Release with allocator stress and
  benchmark, Linux GCC Headless Debug, Linux GLFW/Xvfb smoke, and Windows MSVC
  Debug build/test/client smoke
- Independent Technical Review Board: passed

## M0 Blockers

None. Local Linux validation, the required Ubuntu/Windows CI jobs, and the
independent technical review have all passed.

## M1 Blockers

None. M1 automated, CI, architecture, smoke, manual, and independent-review
gates have passed.

## M2 Blockers

None. M2 local, CI, Windows, smoke, benchmark, and independent-review gates
have passed.

## M3 Blockers

None. M3 implementation, local validation, branch CI, Windows validation,
independent review, closure-branch CI, manual merge, and final `main` CI passed.

## M4 Blockers

None. M4 implementation, validation, independent review, closure-branch CI,
manual merge, and final `main` CI passed. Native Windows Vulkan runtime
validation remains an accepted deferred platform-validation item, not an M4
closure blocker, and must be performed when a suitable environment becomes
available.

## M5 Blockers

Windows MSVC test verification of the two local portability corrections,
followed by a clean branch CI run and independent review. M5 remains in
progress; no closure or milestone-completion claim has been made.

## Last Issue Identified

The current published M5 branch builds under Windows MSVC but has two failing
tests. The case-collision fixture relied on filesystem entries that cannot
coexist on the normal Windows runner, while every cached successful load
constructed `AssetError::message` and incurred one MSVC Debug allocation. The
local corrections use host-independent synthetic alias validation and inactive
optional error storage on success, and await Windows CI verification.

## Exact Next Action

Push the reviewed local correction without force, then inspect the resulting
GitHub Actions run:

```bash
git push origin m5-asset-pipeline
```

If every required job passes, obtain independent review before any further M5
implementation or closure work.

## Next Milestone

**M5 – Asset Pipeline**

**IN PROGRESS.** The approved M5 implementation exists on
`m5-asset-pipeline`. Windows CI confirmation and independent review remain open;
M5 must not be marked complete or advanced until those gates pass.

## Agent Handover Instructions

At every meaningful stopping point, update this file so it accurately reflects:

- active milestone
- committed repository state
- validation results
- current blockers
- exact next action

Do not record uncommitted work as completed.
Do not claim CI success until GitHub Actions confirms it.
Do not advance to the next milestone without explicit approval.
