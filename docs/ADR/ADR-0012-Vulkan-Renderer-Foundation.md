# ADR-0012 Vulkan Renderer Foundation

## Status

Accepted

## Context

M4 introduces the first desktop renderer while preserving the platform-first
dependency direction, headless operation, and gameplay authority established
by M0 through M3. It must prove a real indexed 3D Vulkan path without
prematurely implementing the later asset, world, camera, or optimisation
milestones.

## Decision

### Ownership and dependencies

- The application owns the desktop platform before the renderer and destroys
  the renderer before the platform/window.
- The platform integration boundary owns `IVulkanSurfaceCapability`.
  `IDesktopPlatform` exposes that lifetime-bound capability; the renderer
  consumes it without receiving a `GLFWwindow`.
- The renderer owns the created `VkSurfaceKHR` and destroys it before the
  platform destroys the window. Platform headers do not depend on renderer
  headers.
- The Vulkan renderer is a single-threaded, non-authoritative engine subsystem.
  It consumes camera values and cannot mutate gameplay or authoritative
  simulation state. Rendering cadence remains independent of the permanent
  60 Hz simulation cadence.
- Ordinary core, gameplay, tools, and headless configurations do not include,
  fetch, build, or link the desktop capability, GLFW, Vulkan, volk, GLM,
  renderer, or shaders.

### Vulkan and presentation

- Vulkan 1.3, dynamic rendering, and synchronization2 are required.
- Physical devices are rejected unless they support Vulkan 1.3, dynamic
  rendering, synchronization2, `VK_KHR_swapchain`, presentation, depth
  attachments, and the required memory classes.
- Suitable physical devices, queue families, surface formats, present modes,
  depth formats, composite alpha modes, image counts, and memory types use
  explicit deterministic preference orders and stable tie-breaks. Device and
  timing observations never enter replay data or state hashes.
- The renderer owns the instance, debug messenger, surface, selected device,
  logical device and queues, pipeline state, command infrastructure,
  synchronization primitives, static cube resources, camera resources, and
  swapchain-dependent resources. Shutdown follows the reverse dependency
  order.
- Exactly two frame slots own command pools/buffers, image-acquired
  semaphores, fences, and camera buffers. Frame-slot indices and acquired
  swapchain-image indices are separate domains.
- Each swapchain image owns its render-finished semaphore, depth image/view,
  image view, and current in-flight fence association. Binary
  semaphores/fences govern M4 submission and presentation.
- Swapchain replacement uses `oldSwapchain` and a controlled
  `vkDeviceWaitIdle`. Format-dependent pipelines and all image-dependent
  resources are rebuilt before old resources are destroyed.
- `VK_ERROR_OUT_OF_DATE_KHR` and `VK_SUBOPTIMAL_KHR` trigger recreation.
  Surface loss attempts recovery with the selected device and queue contract;
  device loss and unrecoverable errors fail explicitly.
- A zero framebuffer extent suspends rendering. The existing platform/runtime
  suspension path waits for events, so minimisation does not create a renderer
  busy loop or change simulation determinism.

### Rendering proof and resources

- M4 renders a static indexed coloured 3D cube with a depth attachment.
- Public camera input uses owning, column-major `Matrix4` values. GLM is
  renderer-private and converts those values to the shader representation.
  M7 may replace smoke-camera behaviour without changing Vulkan internals.
- GLSL vertex and fragment shaders are compiled offline to build-tree SPIR-V
  for Vulkan 1.3, with shader warnings treated as errors and `spirv-val`
  validation.
- A concrete internal `DedicatedGpuAllocator` performs one Vulkan memory
  allocation per M4 resource allocation. It applies deterministic memory-type
  selection, validates Vulkan size/alignment requirements, prefers coherent
  host-visible memory, flushes non-coherent ranges correctly, and exposes
  allocation counters. There is no speculative allocator interface hierarchy.
- Static upload lifetime is fence-governed. Swapchain resource lifetime is
  protected by device-idle recreation. A generic deferred GPU-resource
  retirement framework is intentionally deferred until dynamic resources
  require one.
- After preparation, a successful steady-state frame performs zero
  renderer-owned CPU heap allocations and zero GPU allocations. Swapchain
  recreation is outside that steady-state contract and may allocate.

### Validation and portability

- Debug builds enable Khronos validation when available, install a debug
  messenger, count validation diagnostics, and assign useful debug object
  names. Missing validation layers are diagnostic but not a Release runtime
  requirement.
- Pure tests cover deterministic device, queue, surface, depth, extent, image
  count, memory, flush-range, WSI result, matrix, and frame/image-domain
  policies.
- Linux integration uses a real Vulkan path under Xvfb with Mesa lavapipe
  explicitly selected. Native Linux physical-device validation is also
  required where available.
- Release evidence measures repeated presentations after warm-up and verifies
  the exact presentation count, zero validation-error delta, and zero
  renderer-owned CPU/GPU allocation delta. Timing is evidence only and has no
  universal threshold.
- Windows builds retain pure-policy, compilation, and automated test coverage.
  Native Windows Vulkan runtime/presentation validation depends on access to a
  suitable Windows Vulkan environment. When that environment is unavailable at
  milestone closure, independent review may accept it as deferred platform
  validation rather than blocking closure; it remains tracked for validation
  when a suitable environment becomes available.

## Deferred canonical renderer requirements

M4 establishes the Vulkan renderer foundation and proves indexed 3D rendering
with depth and camera data. It does not complete every renderer requirement in
the canonical specification.

The following remain canonical but are intentionally deferred until their
supporting architecture exists:

- general asset-managed mesh resources and texture resources/texture-backed
  rendering: M5 asset pipeline and later renderer integration;
- scene/world extraction: M6 world foundation;
- final isometric camera behaviour: M7 camera/input;
- batching/instancing and frustum culling: later scene and profiling-led
  renderer milestones.

M4 also does not add ECS rendering integration, a render graph, bindless
descriptors, timeline semaphores, asynchronous compute/transfer scheduling,
multithreaded command recording, VMA, or a generic resource-retirement system.

## Consequences

The desktop application gains a production-oriented Vulkan foundation with
explicit ownership and recovery seams. Vulkan remains isolated from gameplay
and headless builds. Later milestones can introduce resource handles, scene
extraction, camera behaviour, and measured optimisation without changing the
platform dependency direction or exposing Vulkan types to authoritative code.
