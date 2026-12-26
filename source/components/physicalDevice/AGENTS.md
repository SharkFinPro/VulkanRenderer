# AGENTS.md - Physical device

Agents load this file when they read a file in `source/components/physicalDevice/`. It holds what a change here must
keep.

- **One feature table.** The features the engine needs are the `FeatureSpec` tables in `PhysicalDevice.cpp` (core,
  1.2 and 1.3, plus the ray-tracing-only set). They drive both the suitability check and the chain `LogicalDevice`
  enables (`PhysicalDevice::makeEnabledFeatures`). A new feature goes in a table, never straight into
  `LogicalDevice`, or a GPU without it passes selection and fails in `vkCreateDevice`.
- **Suitability.** A GPU qualifies with Vulkan 1.3, graphics, compute and present queue families,
  `deviceExtensions`, a swapchain format and present mode for the window surface, subgroup ballot and arithmetic
  operations in the fragment stage (the lit fragment shaders cull lights per subgroup), `storageBuffersPerStage`
  storage buffers per stage (raise it with a binding added to the fullest stage), and every required feature. If none
  qualifies, startup throws one line per device naming the first thing it lacks; keep that message built without
  `std::format`, which CI's Linux standard library lacks.
- **Ray tracing is optional.** It needs `rayTracingDeviceExtensions`, the ray-tracing feature set (including
  `rayQuery`, which the object hit shader's shadow rays use), subgroup arithmetic operations in the closest hit stage
  (its light loops run in step across a subgroup) and a `maxRayRecursionDepth` of at least `rayRecursionDepth`
  (`RayRecursion.h`, which the pipeline requests too); without any of them the engine rasterizes, and code that
  creates ray tracing resources (buffer usages, BLAS/TLAS) checks `supportsRayTracing()` first.
- **Relaxed extended instruction is optional.** `VK_KHR_shader_relaxed_extended_instruction` and its feature are
  enabled when the chosen GPU has them (`supportsRelaxedExtendedInstruction()`), because shaders built with debug info
  can use `OpExtInstWithForwardRefsKHR`. It is not in the required tables and never affects selection.
- **Host query reset and memory budget are optional.** The `hostQueryReset` feature (needed for GPU timing) and
  `VK_EXT_memory_budget` are enabled when the chosen GPU has them (`supportsHostQueryReset()`,
  `supportsMemoryBudget()`); like relaxed extended instruction they never affect selection. See
  [profiling.md](../../../docs/architecture/profiling.md).
- **Preference** among suitable GPUs is `isPreferredDevice` in `DeviceRanking.cpp`, checked by the `deviceRanking`
  headless test: device type (discrete, integrated, virtual, other, CPU), then ray tracing, then device-local
  memory; a tie keeps the device enumerated first.
- **Formats.** The fixed `R8G8B8A8Unorm`/`R8G8B8A8Uint` image formats and the scene's `R16G16B16A16Sfloat`
  (multisampled, blended and resolved color attachment, sampled, storage) are mandatory in the Vulkan spec for the uses
  here, so they have no fallback; the depth format is chosen from supported candidates. The bloom chain's format
  (`getBloomFormat`) is `B10G11R11UfloatPack32` when it supports blending and linear filtering as a color attachment,
  else RGBA16F. The spec makes those features mandatory for B10G11R11, so the RGBA16F fallback is defensive.
- `GpuCapabilities` is public API, returned by `VulkanEngine::getGpuCapabilities()`. Keep it a plain struct on
  `vulkan.hpp`, not the RAII header, and keep the name: `DeviceCapabilities` is a `wingdi.h` macro.
