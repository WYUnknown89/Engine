#include "arpg/renderer/renderer.hpp"

#include "arpg/core/detail/lifetime_token.hpp"
#include "arpg/logging/logger.hpp"
#include "arpg/platform/desktop_platform.hpp"
#include "arpg/platform/vulkan_surface_capability.hpp"
#include "detail/dedicated_gpu_allocator.hpp"
#include "detail/renderer_policy.hpp"
#include "detail/shader_loader.hpp"
#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
#include "detail/renderer_test_hooks.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <memory_resource>
#include <new>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <volk.h>

namespace arpg::renderer {
namespace {

constexpr std::uint32_t frame_slot_count = 2U;
constexpr std::uint32_t cube_index_count = 36U;
constexpr const char* portability_subset_extension_name = "VK_KHR_portability_subset";

template <typename Structure> [[nodiscard]] auto vk_structure(const VkStructureType type) noexcept -> Structure {
    Structure result{};
    result.sType = type;
    return result;
}

template <typename Handle> [[nodiscard]] auto handle_value(const Handle handle) noexcept -> std::uint64_t {
    if constexpr (std::is_pointer_v<Handle>) {
        return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(handle));
    } else {
        return static_cast<std::uint64_t>(handle);
    }
}

template <typename Callback> class ScopeExit final {
  public:
    explicit ScopeExit(Callback callback) noexcept : callback_(std::move(callback)) {}
    ~ScopeExit() noexcept { callback_(); }

    ScopeExit(const ScopeExit&) = delete;
    auto operator=(const ScopeExit&) -> ScopeExit& = delete;

  private:
    Callback callback_;
};

template <typename Callback> [[nodiscard]] auto make_scope_exit(Callback callback) noexcept -> ScopeExit<Callback> {
    return ScopeExit<Callback>{std::move(callback)};
}

#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
struct RendererTestState {
    detail::testing::RecreationAllocationPoint failure_point{detail::testing::RecreationAllocationPoint::none};
    detail::testing::SwapchainLifetimeObservations observations{};
    bool force_recreation{false};
};

[[nodiscard]] auto renderer_test_state() noexcept -> RendererTestState& {
    static RendererTestState state{};
    return state;
}

void recreation_allocation_checkpoint(const detail::testing::RecreationAllocationPoint point) {
    auto& state = renderer_test_state();
    if (state.failure_point == point) {
        state.failure_point = detail::testing::RecreationAllocationPoint::none;
        throw std::bad_alloc{};
    }
}

[[nodiscard]] auto consume_forced_recreation() noexcept -> bool {
    auto& state = renderer_test_state();
    const auto forced = state.force_recreation;
    state.force_recreation = false;
    return forced;
}
#endif

class CountingMemoryResource final : public std::pmr::memory_resource {
  public:
    [[nodiscard]] auto allocation_count() const noexcept -> std::uint64_t { return allocation_count_; }

  private:
    [[nodiscard]] auto do_allocate(const std::size_t bytes, const std::size_t alignment) -> void* override {
        if (allocation_count_ != std::numeric_limits<std::uint64_t>::max()) {
            ++allocation_count_;
        }
        return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    }

    void do_deallocate(void* const pointer, const std::size_t bytes, const std::size_t alignment) override {
        std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
    }

    [[nodiscard]] auto do_is_equal(const std::pmr::memory_resource& other) const noexcept -> bool override {
        return this == &other;
    }

    std::uint64_t allocation_count_{0U};
};

struct Buffer {
    VkBuffer handle{VK_NULL_HANDLE};
    detail::GpuAllocation allocation{};
};

struct BufferCreateRequest {
    VkDeviceSize size{0U};
    VkBufferUsageFlags usage{0U};
    detail::MemoryPreference memory{};
    bool mapped{false};
};

struct DepthImage {
    VkImage handle{VK_NULL_HANDLE};
    VkImageView view{VK_NULL_HANDLE};
    detail::GpuAllocation allocation{};
    bool initialized{false};
};

struct TextureImage {
    VkImage handle{VK_NULL_HANDLE};
    VkImageView view{VK_NULL_HANDLE};
    VkSampler sampler{VK_NULL_HANDLE};
    detail::GpuAllocation allocation{};
};

struct GpuMeshResource {
    assets::AssetId id{};
    assets::Sha256Digest digest{};
    Buffer buffer{};
    VkDeviceSize index_offset{0U};
    std::uint32_t index_count{0U};
};

struct GpuTextureResource {
    assets::AssetId id{};
    assets::Sha256Digest digest{};
    TextureImage image{};
};

struct FrameContext {
    VkCommandPool command_pool{VK_NULL_HANDLE};
    VkCommandBuffer command_buffer{VK_NULL_HANDLE};
    VkFence fence{VK_NULL_HANDLE};
    VkSemaphore image_acquired{VK_NULL_HANDLE};
    Buffer camera_buffer{};
    VkDescriptorSet descriptor_set{VK_NULL_HANDLE};
};

struct SwapchainImage {
    VkImage handle{VK_NULL_HANDLE};
    VkImageView view{VK_NULL_HANDLE};
    DepthImage depth{};
    VkSemaphore render_finished{VK_NULL_HANDLE};
    VkFence in_flight{VK_NULL_HANDLE};
    bool initialized{false};
};

struct SwapchainState {
    explicit SwapchainState(std::pmr::memory_resource* const resource) : images(resource) {}

    VkSwapchainKHR handle{VK_NULL_HANDLE};
    VkFormat format{VK_FORMAT_UNDEFINED};
    VkColorSpaceKHR colour_space{VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    VkPresentModeKHR present_mode{VK_PRESENT_MODE_FIFO_KHR};
    VkExtent2D extent{};
    std::uint32_t source_width{0U};
    std::uint32_t source_height{0U};
    std::pmr::vector<SwapchainImage> images;
};

void swap_swapchain_states(SwapchainState& left, SwapchainState& right) noexcept {
    using std::swap;
    swap(left.handle, right.handle);
    swap(left.format, right.format);
    swap(left.colour_space, right.colour_space);
    swap(left.present_mode, right.present_mode);
    swap(left.extent, right.extent);
    swap(left.source_width, right.source_width);
    swap(left.source_height, right.source_height);
    left.images.swap(right.images);
}

struct Vertex {
    std::array<float, 3U> position{};
    std::array<float, 3U> colour{};
};

struct PipelineFormats {
    VkFormat colour{VK_FORMAT_UNDEFINED};
    VkFormat depth{VK_FORMAT_UNDEFINED};
};

constexpr std::array cube_vertices{
    Vertex{{-0.5F, -0.5F, -0.5F}, {0.1F, 0.2F, 0.9F}}, Vertex{{0.5F, -0.5F, -0.5F}, {0.9F, 0.2F, 0.1F}},
    Vertex{{0.5F, 0.5F, -0.5F}, {0.9F, 0.8F, 0.1F}},   Vertex{{-0.5F, 0.5F, -0.5F}, {0.1F, 0.8F, 0.2F}},
    Vertex{{-0.5F, -0.5F, 0.5F}, {0.2F, 0.3F, 1.0F}},  Vertex{{0.5F, -0.5F, 0.5F}, {1.0F, 0.3F, 0.2F}},
    Vertex{{0.5F, 0.5F, 0.5F}, {1.0F, 0.9F, 0.2F}},    Vertex{{-0.5F, 0.5F, 0.5F}, {0.2F, 0.9F, 0.3F}},
};

constexpr std::array<std::uint32_t, cube_index_count> cube_indices{
    0U, 2U, 1U, 0U, 3U, 2U, 4U, 5U, 6U, 4U, 6U, 7U, 0U, 1U, 5U, 0U, 5U, 4U,
    2U, 3U, 7U, 2U, 7U, 6U, 1U, 2U, 6U, 1U, 6U, 5U, 3U, 0U, 4U, 3U, 4U, 7U,
};

[[nodiscard]] auto contains_extension(const std::span<const VkExtensionProperties> extensions,
                                      const char* const name) noexcept -> bool {
    return std::any_of(extensions.begin(), extensions.end(),
                       [name](const auto& extension) { return std::strcmp(extension.extensionName, name) == 0; });
}

[[nodiscard]] auto valid_mesh_asset(const assets::MeshAsset& mesh) noexcept -> bool {
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.submeshes.empty() ||
        mesh.vertices.size() > std::numeric_limits<std::uint32_t>::max() ||
        mesh.indices.size() > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    for (const auto& vertex : mesh.vertices) {
        const auto finite = [](const float value) { return std::isfinite(value); };
        if (!std::all_of(vertex.position.begin(), vertex.position.end(), finite) ||
            !std::all_of(vertex.normal.begin(), vertex.normal.end(), finite) ||
            !std::all_of(vertex.uv.begin(), vertex.uv.end(), finite)) {
            return false;
        }
    }
    if (std::any_of(mesh.indices.begin(), mesh.indices.end(),
                    [&](const std::uint32_t index) { return index >= mesh.vertices.size(); })) {
        return false;
    }
    return std::all_of(mesh.submeshes.begin(), mesh.submeshes.end(), [&](const assets::MeshSubmesh& submesh) {
        return submesh.index_count != 0U && submesh.first_index <= mesh.indices.size() &&
               submesh.index_count <= mesh.indices.size() - submesh.first_index;
    });
}

[[nodiscard]] auto valid_texture_asset(const assets::TextureAsset& texture) noexcept -> bool {
    if (texture.width == 0U || texture.height == 0U ||
        (texture.colour_space != assets::ColourSpace::srgb && texture.colour_space != assets::ColourSpace::linear) ||
        (texture.alpha_mode != assets::AlphaMode::straight && texture.alpha_mode != assets::AlphaMode::opaque)) {
        return false;
    }
    const auto width = static_cast<std::uint64_t>(texture.width);
    const auto height = static_cast<std::uint64_t>(texture.height);
    if (width > std::numeric_limits<std::uint64_t>::max() / height ||
        width * height > std::numeric_limits<std::uint64_t>::max() / 4ULL ||
        width * height * 4ULL != texture.rgba8.size()) {
        return false;
    }
    if (texture.alpha_mode == assets::AlphaMode::opaque) {
        for (std::size_t index = 3U; index < texture.rgba8.size(); index += 4U) {
            if (texture.rgba8[index] != 255U) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
namespace detail::testing {

void reset_swapchain_lifetime_observations() noexcept { renderer_test_state() = {}; }

auto swapchain_lifetime_observations() noexcept -> SwapchainLifetimeObservations {
    return renderer_test_state().observations;
}

void force_next_swapchain_recreation() noexcept { renderer_test_state().force_recreation = true; }

void fail_next_recreation_allocation_at(const RecreationAllocationPoint point) noexcept {
    renderer_test_state().failure_point = point;
}

} // namespace detail::testing
#endif

class Renderer::Impl {
  public:
    explicit Impl(RendererCreateInfo create_info)
        : platform_(create_info.platform), logger_(create_info.logger),
          vertex_shader_(create_info.shaders.vertex.begin(), create_info.shaders.vertex.end()),
          fragment_shader_(create_info.shaders.fragment.begin(), create_info.shaders.fragment.end()),
          swapchain_(&cpu_resource_), owner_token_(core::detail::acquire_lifetime_token()) {}

    ~Impl() { shutdown(); }

    Impl(const Impl&) = delete;
    auto operator=(const Impl&) -> Impl& = delete;

    [[nodiscard]] auto initialize() -> RendererError;
    [[nodiscard]] auto render(const FrameInput& input) noexcept -> FrameResult;
    [[nodiscard]] auto upload_mesh(const assets::AssetId& id, const assets::Sha256Digest& digest,
                                   const assets::MeshAsset& mesh) -> GpuUploadResult<GpuMeshHandle>;
    [[nodiscard]] auto upload_texture(const assets::AssetId& id, const assets::Sha256Digest& digest,
                                      const assets::TextureAsset& texture) -> GpuUploadResult<GpuTextureHandle>;
    void shutdown() noexcept;

    [[nodiscard]] auto statistics() const noexcept -> RendererStatistics {
        auto result = statistics_;
        result.renderer_cpu_allocations = cpu_resource_.allocation_count();
        result.gpu_allocations = gpu_allocator_.allocation_count();
        result.resident_meshes = static_cast<std::uint32_t>(meshes_.size());
        result.resident_textures = static_cast<std::uint32_t>(textures_.size());
        return result;
    }
    [[nodiscard]] auto info() const noexcept -> RendererInfo { return info_; }
    [[nodiscard]] auto last_error() const noexcept -> std::string_view {
        return {error_message_.data(), error_length_};
    }

  private:
    struct Candidate {
        Candidate() { identifiers.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES; }

        VkPhysicalDevice handle{VK_NULL_HANDLE};
        VkPhysicalDeviceProperties properties{};
        VkPhysicalDeviceIDProperties identifiers{};
        VkPhysicalDeviceMemoryProperties memory{};
        detail::QueueSelection queues{};
        VkFormat depth_format{VK_FORMAT_UNDEFINED};
        bool portability_subset{false};
        std::uint64_t device_local_bytes{0U};
    };

    [[nodiscard]] auto create_instance() -> bool;
    [[nodiscard]] auto select_physical_device() -> bool;
    [[nodiscard]] auto create_device() -> bool;
    [[nodiscard]] auto create_pipeline_cache_and_layouts() -> bool;
    [[nodiscard]] auto create_frame_resources() -> bool;
    [[nodiscard]] auto create_cube() -> bool;
    [[nodiscard]] auto recreate_swapchain(bool count_recreation) noexcept -> bool;
    [[nodiscard]] auto recreate_swapchain_transaction(bool count_recreation) -> bool;
    [[nodiscard]] auto recover_surface() noexcept -> bool;
    [[nodiscard]] auto create_pipeline(PipelineFormats formats, VkPipeline& output) -> bool;
    [[nodiscard]] auto create_buffer(BufferCreateRequest request, Buffer& output) -> bool;
    [[nodiscard]] auto create_depth_image(VkExtent2D extent, VkFormat format, DepthImage& output) -> bool;
    void destroy_buffer(Buffer& buffer) noexcept;
    void destroy_depth_image(DepthImage& image) noexcept;
    void destroy_texture_image(TextureImage& image) noexcept;
    void destroy_swapchain(SwapchainState& state) noexcept;
    [[nodiscard]] auto flush_allocation(const detail::GpuAllocation& allocation, VkDeviceSize offset,
                                        VkDeviceSize size) noexcept -> bool;
    [[nodiscard]] auto record_frame(FrameContext& frame, SwapchainImage& image, std::uint32_t image_index,
                                    const FrameInput& input) noexcept -> bool;
    [[nodiscard]] auto update_camera(FrameContext& frame, const CameraMatrices& camera) noexcept -> bool;
    [[nodiscard]] auto handle_surface_loss() noexcept -> bool;
    void set_error(RendererError error, std::string_view message) noexcept;
    void log(logging::LogSeverity severity, std::string_view message) noexcept;
    void name_object(VkObjectType type, std::uint64_t handle, const char* name) noexcept;

    static VKAPI_ATTR auto VKAPI_CALL debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                     VkDebugUtilsMessageTypeFlagsEXT,
                                                     const VkDebugUtilsMessengerCallbackDataEXT* data,
                                                     void* user_data) noexcept -> VkBool32;

    platform::IDesktopPlatform& platform_;
    logging::Logger& logger_;
    std::vector<std::uint32_t> vertex_shader_;
    std::vector<std::uint32_t> fragment_shader_;
    CountingMemoryResource cpu_resource_{};
    RendererStatistics statistics_{};
    RendererInfo info_{};
    RendererError error_{RendererError::none};
    std::array<char, 512U> error_message_{};
    std::size_t error_length_{0U};

    VkInstance instance_{VK_NULL_HANDLE};
    VkDebugUtilsMessengerEXT debug_messenger_{VK_NULL_HANDLE};
    VkSurfaceKHR surface_{VK_NULL_HANDLE};
    VkPhysicalDevice physical_device_{VK_NULL_HANDLE};
    VkPhysicalDeviceProperties physical_properties_{};
    VkPhysicalDeviceMemoryProperties memory_properties_{};
    detail::QueueSelection queues_{};
    VkFormat depth_format_{VK_FORMAT_UNDEFINED};
    bool portability_subset_{false};

    VkDevice device_{VK_NULL_HANDLE};
    VolkDeviceTable device_table_{};
    VkQueue graphics_queue_{VK_NULL_HANDLE};
    VkQueue present_queue_{VK_NULL_HANDLE};
    detail::DedicatedGpuAllocator gpu_allocator_{};

    VkPipelineCache pipeline_cache_{VK_NULL_HANDLE};
    VkDescriptorSetLayout descriptor_set_layout_{VK_NULL_HANDLE};
    VkPipelineLayout pipeline_layout_{VK_NULL_HANDLE};
    VkDescriptorPool descriptor_pool_{VK_NULL_HANDLE};
    VkPipeline pipeline_{VK_NULL_HANDLE};
    VkFormat pipeline_colour_format_{VK_FORMAT_UNDEFINED};
    VkFormat pipeline_depth_format_{VK_FORMAT_UNDEFINED};

    std::array<FrameContext, frame_slot_count> frames_{};
    std::uint32_t frame_slot_{0U};
    Buffer cube_buffer_{};
    VkDeviceSize index_offset_{sizeof(cube_vertices)};
    std::vector<GpuMeshResource> meshes_{};
    std::vector<GpuTextureResource> textures_{};
    SwapchainState swapchain_;
    std::uint64_t owner_token_{0U};
    bool initialized_{false};
    bool fatal_{false};
    bool surface_recovery_attempted_{false};
};

void Renderer::Impl::set_error(const RendererError error, const std::string_view message) noexcept {
    error_ = error;
    error_length_ = std::min(message.size(), error_message_.size() - 1U);
    if (error_length_ > 0U) {
        std::memcpy(error_message_.data(), message.data(), error_length_);
    }
    error_message_[error_length_] = '\0';
}

void Renderer::Impl::log(const logging::LogSeverity severity, const std::string_view message) noexcept {
    static_cast<void>(logger_.write(severity, "renderer.vulkan", message));
}

void Renderer::Impl::name_object(const VkObjectType type, const std::uint64_t handle, const char* const name) noexcept {
    if (device_ == VK_NULL_HANDLE || handle == 0U || vkSetDebugUtilsObjectNameEXT == nullptr) {
        return;
    }
    auto name_info = vk_structure<VkDebugUtilsObjectNameInfoEXT>(VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT);
    name_info.objectType = type;
    name_info.objectHandle = handle;
    name_info.pObjectName = name;
    static_cast<void>(vkSetDebugUtilsObjectNameEXT(device_, &name_info));
}

auto Renderer::Impl::debug_callback(const VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                    VkDebugUtilsMessageTypeFlagsEXT,
                                    const VkDebugUtilsMessengerCallbackDataEXT* const data,
                                    void* const user_data) noexcept -> VkBool32 {
    auto* const implementation = static_cast<Impl*>(user_data);
    if (implementation == nullptr) {
        return VK_FALSE;
    }
    auto log_severity = logging::LogSeverity::debug;
    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0U) {
        log_severity = logging::LogSeverity::error;
        if (implementation->statistics_.validation_errors != std::numeric_limits<std::uint64_t>::max()) {
            ++implementation->statistics_.validation_errors;
        }
    } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0U) {
        log_severity = logging::LogSeverity::warning;
        if (implementation->statistics_.validation_warnings != std::numeric_limits<std::uint64_t>::max()) {
            ++implementation->statistics_.validation_warnings;
        }
    } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT) != 0U) {
        log_severity = logging::LogSeverity::trace;
    }
    const auto* const message =
        data == nullptr || data->pMessage == nullptr ? "Vulkan validation message unavailable" : data->pMessage;
    implementation->log(log_severity, message);
    return VK_FALSE;
}

auto Renderer::Impl::create_instance() -> bool {
    if (volkInitialize() != VK_SUCCESS) {
        set_error(RendererError::vulkan_unavailable, "Failed to initialize the Vulkan loader through volk");
        return false;
    }
    const auto loader_version = volkGetInstanceVersion();
    if (loader_version < VK_API_VERSION_1_3) {
        set_error(RendererError::incompatible_vulkan, "Vulkan 1.3 loader support is required");
        return false;
    }

    std::uint32_t extension_count = 0U;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, nullptr) != VK_SUCCESS) {
        set_error(RendererError::vulkan_unavailable, "Failed to enumerate Vulkan instance extensions");
        return false;
    }
    std::vector<VkExtensionProperties> available_extensions(extension_count);
    if (vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, available_extensions.data()) != VK_SUCCESS) {
        set_error(RendererError::vulkan_unavailable, "Failed to read Vulkan instance extensions");
        return false;
    }

    const auto required = platform_.vulkan_surface_capability().required_instance_extensions();
    if (required.empty()) {
        set_error(RendererError::surface_failure, "GLFW did not provide required Vulkan surface extensions");
        return false;
    }
    std::vector<const char*> extensions;
    extensions.reserve(required.size() + 2U);
    for (const auto* const name : required) {
        if (name == nullptr || !contains_extension(available_extensions, name)) {
            set_error(RendererError::surface_failure, "A GLFW-required Vulkan instance extension is unavailable");
            return false;
        }
        extensions.push_back(name);
    }

    const auto has_debug_utils = contains_extension(available_extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (has_debug_utils) {
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }
    const auto has_portability =
        contains_extension(available_extensions, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (has_portability) {
        extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    }

    std::vector<const char*> layers;
#if ARPG_ENABLE_ASSERTIONS
    std::uint32_t layer_count = 0U;
    if (vkEnumerateInstanceLayerProperties(&layer_count, nullptr) == VK_SUCCESS) {
        std::vector<VkLayerProperties> available_layers(layer_count);
        if (vkEnumerateInstanceLayerProperties(&layer_count, available_layers.data()) == VK_SUCCESS) {
            const auto validation_available =
                std::any_of(available_layers.begin(), available_layers.end(), [](const auto& layer) {
                    return std::strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0;
                });
            if (validation_available) {
                layers.push_back("VK_LAYER_KHRONOS_validation");
                statistics_.validation_enabled = true;
            } else {
                log(logging::LogSeverity::warning,
                    "VK_LAYER_KHRONOS_validation is unavailable; continuing without validation");
            }
        }
    }
#endif

    auto application_info = vk_structure<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    application_info.pApplicationName = "ARPG Engine";
    application_info.applicationVersion = VK_MAKE_API_VERSION(0U, 0U, 1U, 0U);
    application_info.pEngineName = "ARPG Engine";
    application_info.engineVersion = VK_MAKE_API_VERSION(0U, 0U, 1U, 0U);
    application_info.apiVersion = VK_API_VERSION_1_3;
    auto debug_info =
        vk_structure<VkDebugUtilsMessengerCreateInfoEXT>(VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT);
    debug_info.messageSeverity =
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    debug_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                             VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                             VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    debug_info.pfnUserCallback = debug_callback;
    debug_info.pUserData = this;
    auto create_info = vk_structure<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    create_info.pNext = has_debug_utils && statistics_.validation_enabled ? &debug_info : nullptr;
    create_info.flags =
        has_portability ? static_cast<VkInstanceCreateFlags>(VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR) : 0U;
    create_info.pApplicationInfo = &application_info;
    create_info.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    create_info.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();
    create_info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    create_info.ppEnabledExtensionNames = extensions.data();
    const auto result = vkCreateInstance(&create_info, nullptr, &instance_);
    if (result != VK_SUCCESS) {
        set_error(RendererError::vulkan_unavailable, "vkCreateInstance failed");
        return false;
    }
    volkLoadInstanceOnly(instance_);

    if (has_debug_utils && statistics_.validation_enabled) {
        if (vkCreateDebugUtilsMessengerEXT(instance_, &debug_info, nullptr, &debug_messenger_) != VK_SUCCESS) {
            set_error(RendererError::vulkan_unavailable, "Failed to create Vulkan debug messenger");
            return false;
        }
    }
    if (platform_.vulkan_surface_capability().create_surface(instance_, &surface_) != VK_SUCCESS) {
        set_error(RendererError::surface_failure, "GLFW Vulkan surface creation failed");
        return false;
    }
    return true;
}

auto Renderer::Impl::select_physical_device() -> bool {
    std::uint32_t device_count = 0U;
    if (vkEnumeratePhysicalDevices(instance_, &device_count, nullptr) != VK_SUCCESS || device_count == 0U) {
        set_error(RendererError::no_suitable_device, "No Vulkan physical devices were found");
        return false;
    }
    std::vector<VkPhysicalDevice> devices(device_count);
    if (vkEnumeratePhysicalDevices(instance_, &device_count, devices.data()) != VK_SUCCESS) {
        set_error(RendererError::no_suitable_device, "Failed to enumerate Vulkan physical devices");
        return false;
    }

    std::vector<Candidate> candidates;
    for (const auto device : devices) {
        Candidate candidate{};
        candidate.handle = device;
        auto properties = vk_structure<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        properties.pNext = &candidate.identifiers;
        vkGetPhysicalDeviceProperties2(device, &properties);
        candidate.properties = properties.properties;
        vkGetPhysicalDeviceMemoryProperties(device, &candidate.memory);

        std::array<char, 512U> reason{};
        std::size_t reason_length = 0U;
        const auto reject = [&reason, &reason_length](const std::string_view text) {
            if (reason_length != 0U && reason_length + 2U < reason.size()) {
                reason[reason_length++] = ',';
                reason[reason_length++] = ' ';
            }
            const auto count = std::min(text.size(), reason.size() - reason_length - 1U);
            std::memcpy(reason.data() + reason_length, text.data(), count);
            reason_length += count;
        };

        const auto api_supported = candidate.properties.apiVersion >= VK_API_VERSION_1_3;
        if (!api_supported) {
            reject("API below 1.3");
        }

        auto features13 =
            vk_structure<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
        auto features = vk_structure<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        features.pNext = &features13;
        vkGetPhysicalDeviceFeatures2(device, &features);
        const auto dynamic_rendering = features13.dynamicRendering == VK_TRUE;
        const auto synchronization2 = features13.synchronization2 == VK_TRUE;
        if (!dynamic_rendering) {
            reject("dynamic rendering missing");
        }
        if (!synchronization2) {
            reject("synchronization2 missing");
        }

        std::uint32_t extension_count = 0U;
        static_cast<void>(vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, nullptr));
        std::vector<VkExtensionProperties> extensions(extension_count);
        static_cast<void>(vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, extensions.data()));
        const auto has_swapchain_extension = contains_extension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        if (!has_swapchain_extension) {
            reject("VK_KHR_swapchain missing");
        }
        candidate.portability_subset = contains_extension(extensions, portability_subset_extension_name);

        std::uint32_t family_count = 0U;
        vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, nullptr);
        std::vector<VkQueueFamilyProperties> family_properties(family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, family_properties.data());
        std::vector<detail::QueueFamilyInfo> family_info(family_count);
        for (std::uint32_t index = 0U; index < family_count; ++index) {
            VkBool32 presentation = VK_FALSE;
            static_cast<void>(vkGetPhysicalDeviceSurfaceSupportKHR(device, index, surface_, &presentation));
            family_info[index] = {
                .flags = family_properties[index].queueFlags,
                .presentation_supported = presentation == VK_TRUE,
            };
        }
        candidate.queues = detail::select_queue_families(family_info);
        const auto has_queues = candidate.queues.valid;
        if (!has_queues) {
            reject("graphics/present queues missing");
        }

        std::uint32_t format_count = 0U;
        std::uint32_t mode_count = 0U;
        static_cast<void>(vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface_, &format_count, nullptr));
        static_cast<void>(vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface_, &mode_count, nullptr));
        const auto has_surface_formats = format_count != 0U;
        const auto has_present_modes = mode_count != 0U;
        if (!has_surface_formats || !has_present_modes) {
            reject("swapchain surface support incomplete");
        }

        constexpr std::array depth_formats{VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT,
                                           VK_FORMAT_D24_UNORM_S8_UINT};
        std::array<VkFormatFeatureFlags, depth_formats.size()> depth_features{};
        for (std::size_t index = 0U; index < depth_formats.size(); ++index) {
            VkFormatProperties format_properties{};
            vkGetPhysicalDeviceFormatProperties(device, depth_formats[index], &format_properties);
            depth_features[index] = format_properties.optimalTilingFeatures;
        }
        candidate.depth_format = detail::select_depth_format(depth_features);
        const auto has_depth_attachment = candidate.depth_format != VK_FORMAT_UNDEFINED;
        if (!has_depth_attachment) {
            reject("depth attachment format missing");
        }

        bool has_host_visible = false;
        bool has_device_local = false;
        for (std::uint32_t index = 0U; index < candidate.memory.memoryTypeCount; ++index) {
            const auto flags = candidate.memory.memoryTypes[index].propertyFlags;
            has_host_visible = has_host_visible || (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0U;
            has_device_local = has_device_local || (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0U;
        }
        if (!has_host_visible) {
            reject("host-visible memory missing");
        }
        if (!has_device_local) {
            reject("device-local memory missing");
        }
        for (std::uint32_t index = 0U; index < candidate.memory.memoryHeapCount; ++index) {
            if ((candidate.memory.memoryHeaps[index].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0U) {
                candidate.device_local_bytes =
                    std::max(candidate.device_local_bytes, candidate.memory.memoryHeaps[index].size);
            }
        }

        const detail::DeviceCapabilities capabilities{
            .api_version = candidate.properties.apiVersion,
            .dynamic_rendering = dynamic_rendering,
            .synchronization2 = synchronization2,
            .swapchain_extension = has_swapchain_extension,
            .graphics_and_present_queues = has_queues,
            .surface_formats = has_surface_formats,
            .present_modes = has_present_modes,
            .depth_attachment = has_depth_attachment,
            .host_visible_memory = has_host_visible,
            .device_local_memory = has_device_local,
        };
        const auto suitable = detail::device_is_suitable(capabilities);
        std::array<char, 768U> diagnostic{};
        const auto written =
            suitable
                ? std::snprintf(diagnostic.data(), diagnostic.size(), "device=%s accepted api=%u.%u.%u",
                                candidate.properties.deviceName, VK_API_VERSION_MAJOR(candidate.properties.apiVersion),
                                VK_API_VERSION_MINOR(candidate.properties.apiVersion),
                                VK_API_VERSION_PATCH(candidate.properties.apiVersion))
                : std::snprintf(diagnostic.data(), diagnostic.size(), "device=%s rejected reasons=%.*s",
                                candidate.properties.deviceName, static_cast<int>(reason_length), reason.data());
        if (written > 0) {
            log(suitable ? logging::LogSeverity::info : logging::LogSeverity::warning,
                std::string_view{diagnostic.data(),
                                 std::min(static_cast<std::size_t>(written), diagnostic.size() - 1U)});
        }
        if (suitable) {
            candidates.push_back(candidate);
        }
    }

    if (candidates.empty()) {
        set_error(RendererError::no_suitable_device, "No Vulkan device satisfies the M4 requirements");
        return false;
    }
    std::vector<detail::DeviceRank> ranks;
    ranks.reserve(candidates.size());
    for (const auto& candidate : candidates) {
        detail::DeviceRank rank{
            .type = candidate.properties.deviceType,
            .combined_graphics_present_queue = candidate.queues.combined(),
            .device_local_bytes = candidate.device_local_bytes,
            .vendor_id = candidate.properties.vendorID,
            .device_id = candidate.properties.deviceID,
            .name = candidate.properties.deviceName,
        };
        std::copy_n(candidate.identifiers.deviceUUID, VK_UUID_SIZE, rank.uuid.begin());
        ranks.push_back(rank);
    }
    const auto selected = candidates[detail::select_physical_device_index(ranks)];
    physical_device_ = selected.handle;
    physical_properties_ = selected.properties;
    memory_properties_ = selected.memory;
    queues_ = selected.queues;
    depth_format_ = selected.depth_format;
    portability_subset_ = selected.portability_subset;
    std::snprintf(info_.device_name.data(), info_.device_name.size(), "%s", physical_properties_.deviceName);
    info_.api_version = physical_properties_.apiVersion;
    info_.driver_version = physical_properties_.driverVersion;
    return true;
}

auto Renderer::Impl::create_device() -> bool {
    constexpr float priority = 1.0F;
    std::array<VkDeviceQueueCreateInfo, 2U> queues{};
    queues[0].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queues[0].queueFamilyIndex = queues_.graphics_family;
    queues[0].queueCount = 1U;
    queues[0].pQueuePriorities = &priority;
    std::uint32_t queue_count = 1U;
    if (!queues_.combined()) {
        queues[1].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queues[1].queueFamilyIndex = queues_.present_family;
        queues[1].queueCount = 1U;
        queues[1].pQueuePriorities = &priority;
        queue_count = 2U;
    }
    std::array<const char*, 2U> extension_names{VK_KHR_SWAPCHAIN_EXTENSION_NAME, portability_subset_extension_name};
    const auto extension_count = portability_subset_ ? 2U : 1U;
    auto features13 =
        vk_structure<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    features13.synchronization2 = VK_TRUE;
    features13.dynamicRendering = VK_TRUE;
    auto create_info = vk_structure<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    create_info.pNext = &features13;
    create_info.queueCreateInfoCount = queue_count;
    create_info.pQueueCreateInfos = queues.data();
    create_info.enabledExtensionCount = extension_count;
    create_info.ppEnabledExtensionNames = extension_names.data();
    if (vkCreateDevice(physical_device_, &create_info, nullptr, &device_) != VK_SUCCESS) {
        set_error(RendererError::no_suitable_device, "vkCreateDevice failed");
        return false;
    }
    volkLoadDevice(device_);
    volkLoadDeviceTable(&device_table_, device_);
    gpu_allocator_.initialize(device_, device_table_, memory_properties_,
                              physical_properties_.limits.nonCoherentAtomSize);
    device_table_.vkGetDeviceQueue(device_, queues_.graphics_family, 0U, &graphics_queue_);
    device_table_.vkGetDeviceQueue(device_, queues_.present_family, 0U, &present_queue_);
    name_object(VK_OBJECT_TYPE_QUEUE, handle_value(graphics_queue_), "graphics-queue");
    name_object(VK_OBJECT_TYPE_QUEUE, handle_value(present_queue_), "present-queue");
    return true;
}

auto Renderer::Impl::create_buffer(const BufferCreateRequest request, Buffer& output) -> bool {
    auto buffer_info = vk_structure<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    buffer_info.size = request.size;
    buffer_info.usage = request.usage;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (device_table_.vkCreateBuffer(device_, &buffer_info, nullptr, &output.handle) != VK_SUCCESS) {
        set_error(RendererError::resource_failure, "vkCreateBuffer failed");
        return false;
    }
    VkMemoryRequirements requirements{};
    device_table_.vkGetBufferMemoryRequirements(device_, output.handle, &requirements);
    if (!gpu_allocator_.allocate(requirements, request.memory, request.mapped, output.allocation)) {
        set_error(RendererError::resource_failure, "Dedicated buffer memory allocation failed");
        destroy_buffer(output);
        return false;
    }
    if (device_table_.vkBindBufferMemory(device_, output.handle, output.allocation.memory, 0U) != VK_SUCCESS) {
        set_error(RendererError::resource_failure, "vkBindBufferMemory failed");
        destroy_buffer(output);
        return false;
    }
    return true;
}

void Renderer::Impl::destroy_buffer(Buffer& buffer) noexcept {
    if (device_ == VK_NULL_HANDLE) {
        buffer = {};
        return;
    }
    if (buffer.handle != VK_NULL_HANDLE) {
        device_table_.vkDestroyBuffer(device_, buffer.handle, nullptr);
    }
    gpu_allocator_.release(buffer.allocation);
    buffer = {};
}

auto Renderer::Impl::flush_allocation(const detail::GpuAllocation& allocation, const VkDeviceSize offset,
                                      const VkDeviceSize size) noexcept -> bool {
    if (!gpu_allocator_.flush(allocation, offset, size)) {
        set_error(RendererError::resource_failure, "Invalid non-coherent flush range");
        return false;
    }
    return true;
}

auto Renderer::Impl::create_depth_image(const VkExtent2D extent, const VkFormat format, DepthImage& output) -> bool {
    auto image_info = vk_structure<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = format;
    image_info.extent = {.width = extent.width, .height = extent.height, .depth = 1U};
    image_info.mipLevels = 1U;
    image_info.arrayLayers = 1U;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (device_table_.vkCreateImage(device_, &image_info, nullptr, &output.handle) != VK_SUCCESS) {
        set_error(RendererError::resource_failure, "vkCreateImage failed for depth");
        return false;
    }
    VkMemoryRequirements requirements{};
    device_table_.vkGetImageMemoryRequirements(device_, output.handle, &requirements);
    if (!gpu_allocator_.allocate(
            requirements,
            {.required = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, .preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT}, false,
            output.allocation)) {
        set_error(RendererError::resource_failure, "Dedicated depth memory allocation failed");
        destroy_depth_image(output);
        return false;
    }
    if (device_table_.vkBindImageMemory(device_, output.handle, output.allocation.memory, 0U) != VK_SUCCESS) {
        set_error(RendererError::resource_failure, "Depth image memory binding failed");
        destroy_depth_image(output);
        return false;
    }
    auto view_info = vk_structure<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    view_info.image = output.handle;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = format;
    view_info.components = {.r = VK_COMPONENT_SWIZZLE_IDENTITY,
                            .g = VK_COMPONENT_SWIZZLE_IDENTITY,
                            .b = VK_COMPONENT_SWIZZLE_IDENTITY,
                            .a = VK_COMPONENT_SWIZZLE_IDENTITY};
    view_info.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
                                  .baseMipLevel = 0U,
                                  .levelCount = 1U,
                                  .baseArrayLayer = 0U,
                                  .layerCount = 1U};
    if (device_table_.vkCreateImageView(device_, &view_info, nullptr, &output.view) != VK_SUCCESS) {
        set_error(RendererError::resource_failure, "Depth image view creation failed");
        destroy_depth_image(output);
        return false;
    }
    return true;
}

void Renderer::Impl::destroy_depth_image(DepthImage& image) noexcept {
    if (device_ == VK_NULL_HANDLE) {
        image = {};
        return;
    }
    if (image.view != VK_NULL_HANDLE) {
        device_table_.vkDestroyImageView(device_, image.view, nullptr);
    }
    if (image.handle != VK_NULL_HANDLE) {
        device_table_.vkDestroyImage(device_, image.handle, nullptr);
    }
    gpu_allocator_.release(image.allocation);
    image = {};
}

void Renderer::Impl::destroy_texture_image(TextureImage& image) noexcept {
    if (device_ == VK_NULL_HANDLE) {
        image = {};
        return;
    }
    if (image.sampler != VK_NULL_HANDLE) {
        device_table_.vkDestroySampler(device_, image.sampler, nullptr);
    }
    if (image.view != VK_NULL_HANDLE) {
        device_table_.vkDestroyImageView(device_, image.view, nullptr);
    }
    if (image.handle != VK_NULL_HANDLE) {
        device_table_.vkDestroyImage(device_, image.handle, nullptr);
    }
    gpu_allocator_.release(image.allocation);
    image = {};
}

auto Renderer::Impl::create_pipeline_cache_and_layouts() -> bool {
    const auto cache_info = vk_structure<VkPipelineCacheCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO);
    if (device_table_.vkCreatePipelineCache(device_, &cache_info, nullptr, &pipeline_cache_) != VK_SUCCESS) {
        set_error(RendererError::resource_failure, "Pipeline cache creation failed");
        return false;
    }
    name_object(VK_OBJECT_TYPE_PIPELINE_CACHE, handle_value(pipeline_cache_), "m4-pipeline-cache");
    VkDescriptorSetLayoutBinding camera_binding{};
    camera_binding.binding = 0U;
    camera_binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    camera_binding.descriptorCount = 1U;
    camera_binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    VkDescriptorSetLayoutBinding texture_binding{};
    texture_binding.binding = 1U;
    texture_binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    texture_binding.descriptorCount = 1U;
    texture_binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    const std::array descriptor_bindings{camera_binding, texture_binding};
    auto descriptor_layout_info =
        vk_structure<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    descriptor_layout_info.bindingCount = static_cast<std::uint32_t>(descriptor_bindings.size());
    descriptor_layout_info.pBindings = descriptor_bindings.data();
    if (device_table_.vkCreateDescriptorSetLayout(device_, &descriptor_layout_info, nullptr, &descriptor_set_layout_) !=
        VK_SUCCESS) {
        set_error(RendererError::resource_failure, "Camera descriptor layout creation failed");
        return false;
    }
    name_object(VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT, handle_value(descriptor_set_layout_), "camera-descriptor-layout");
    auto pipeline_layout_info = vk_structure<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    pipeline_layout_info.setLayoutCount = 1U;
    pipeline_layout_info.pSetLayouts = &descriptor_set_layout_;
    if (device_table_.vkCreatePipelineLayout(device_, &pipeline_layout_info, nullptr, &pipeline_layout_) !=
        VK_SUCCESS) {
        set_error(RendererError::resource_failure, "Pipeline layout creation failed");
        return false;
    }
    name_object(VK_OBJECT_TYPE_PIPELINE_LAYOUT, handle_value(pipeline_layout_), "m4-pipeline-layout");
    return true;
}

auto Renderer::Impl::create_frame_resources() -> bool {
    std::array<VkDescriptorPoolSize, 2U> pool_sizes{};
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    pool_sizes[0].descriptorCount = frame_slot_count;
    pool_sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_sizes[1].descriptorCount = frame_slot_count;
    auto pool_info = vk_structure<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    pool_info.maxSets = frame_slot_count;
    pool_info.poolSizeCount = static_cast<std::uint32_t>(pool_sizes.size());
    pool_info.pPoolSizes = pool_sizes.data();
    if (device_table_.vkCreateDescriptorPool(device_, &pool_info, nullptr, &descriptor_pool_) != VK_SUCCESS) {
        set_error(RendererError::resource_failure, "Camera descriptor pool creation failed");
        return false;
    }
    name_object(VK_OBJECT_TYPE_DESCRIPTOR_POOL, handle_value(descriptor_pool_), "camera-descriptor-pool");
    std::array<VkDescriptorSetLayout, frame_slot_count> layouts{};
    layouts.fill(descriptor_set_layout_);
    std::array<VkDescriptorSet, frame_slot_count> descriptor_sets{};
    auto descriptor_allocate_info =
        vk_structure<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
    descriptor_allocate_info.descriptorPool = descriptor_pool_;
    descriptor_allocate_info.descriptorSetCount = frame_slot_count;
    descriptor_allocate_info.pSetLayouts = layouts.data();
    if (device_table_.vkAllocateDescriptorSets(device_, &descriptor_allocate_info, descriptor_sets.data()) !=
        VK_SUCCESS) {
        set_error(RendererError::resource_failure, "Camera descriptor allocation failed");
        return false;
    }

    for (std::uint32_t index = 0U; index < frame_slot_count; ++index) {
        auto& frame = frames_[index];
        auto command_pool_info = vk_structure<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        command_pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        command_pool_info.queueFamilyIndex = queues_.graphics_family;
        if (device_table_.vkCreateCommandPool(device_, &command_pool_info, nullptr, &frame.command_pool) !=
            VK_SUCCESS) {
            set_error(RendererError::resource_failure, "Frame command pool creation failed");
            return false;
        }
        name_object(VK_OBJECT_TYPE_COMMAND_POOL, handle_value(frame.command_pool),
                    index == 0U ? "frame-0-command-pool" : "frame-1-command-pool");
        auto command_buffer_info =
            vk_structure<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        command_buffer_info.commandPool = frame.command_pool;
        command_buffer_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        command_buffer_info.commandBufferCount = 1U;
        if (device_table_.vkAllocateCommandBuffers(device_, &command_buffer_info, &frame.command_buffer) !=
            VK_SUCCESS) {
            set_error(RendererError::resource_failure, "Frame command buffer allocation failed");
            return false;
        }
        name_object(VK_OBJECT_TYPE_COMMAND_BUFFER, handle_value(frame.command_buffer),
                    index == 0U ? "frame-0-command-buffer" : "frame-1-command-buffer");
        auto fence_info = vk_structure<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        const auto semaphore_info = vk_structure<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        if (device_table_.vkCreateFence(device_, &fence_info, nullptr, &frame.fence) != VK_SUCCESS ||
            device_table_.vkCreateSemaphore(device_, &semaphore_info, nullptr, &frame.image_acquired) != VK_SUCCESS) {
            set_error(RendererError::resource_failure, "Frame synchronization creation failed");
            return false;
        }
        name_object(VK_OBJECT_TYPE_FENCE, handle_value(frame.fence), index == 0U ? "frame-0-fence" : "frame-1-fence");
        name_object(VK_OBJECT_TYPE_SEMAPHORE, handle_value(frame.image_acquired),
                    index == 0U ? "frame-0-image-acquired" : "frame-1-image-acquired");
        if (!create_buffer({.size = sizeof(Matrix4),
                            .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                            .memory = {.required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                       .preferred = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT},
                            .mapped = true},
                           frame.camera_buffer)) {
            return false;
        }
        name_object(VK_OBJECT_TYPE_BUFFER, handle_value(frame.camera_buffer.handle),
                    index == 0U ? "frame-0-camera-buffer" : "frame-1-camera-buffer");
        frame.descriptor_set = descriptor_sets[index];
        VkDescriptorBufferInfo buffer_info{};
        buffer_info.buffer = frame.camera_buffer.handle;
        buffer_info.offset = 0U;
        buffer_info.range = sizeof(Matrix4);
        auto descriptor_write = vk_structure<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
        descriptor_write.dstSet = frame.descriptor_set;
        descriptor_write.dstBinding = 0U;
        descriptor_write.descriptorCount = 1U;
        descriptor_write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        descriptor_write.pBufferInfo = &buffer_info;
        device_table_.vkUpdateDescriptorSets(device_, 1U, &descriptor_write, 0U, nullptr);
    }
    return true;
}

auto Renderer::Impl::create_cube() -> bool {
    const auto vertex_bytes = static_cast<VkDeviceSize>(sizeof(cube_vertices));
    const auto index_bytes = static_cast<VkDeviceSize>(sizeof(cube_indices));
    const auto total_bytes = vertex_bytes + index_bytes;
    Buffer staging{};
    if (!create_buffer({.size = total_bytes,
                        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        .memory = {.required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                   .preferred = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT},
                        .mapped = true},
                       staging)) {
        return false;
    }
    std::memcpy(staging.allocation.mapped, cube_vertices.data(), sizeof(cube_vertices));
    auto* const index_destination =
        static_cast<std::byte*>(staging.allocation.mapped) + static_cast<std::ptrdiff_t>(vertex_bytes);
    std::memcpy(index_destination, cube_indices.data(), sizeof(cube_indices));
    if (!flush_allocation(staging.allocation, 0U, total_bytes)) {
        destroy_buffer(staging);
        return false;
    }
    if (!create_buffer({.size = total_bytes,
                        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                 VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                        .memory = {.required = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   .preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT},
                        .mapped = false},
                       cube_buffer_)) {
        destroy_buffer(staging);
        return false;
    }
    name_object(VK_OBJECT_TYPE_BUFFER, handle_value(cube_buffer_.handle), "m4-cube-vertex-index-buffer");

    VkCommandPool upload_pool = VK_NULL_HANDLE;
    VkCommandBuffer upload_buffer = VK_NULL_HANDLE;
    VkFence upload_fence = VK_NULL_HANDLE;
    auto pool_info = vk_structure<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = queues_.graphics_family;
    if (device_table_.vkCreateCommandPool(device_, &pool_info, nullptr, &upload_pool) != VK_SUCCESS) {
        set_error(RendererError::resource_failure, "Upload command pool creation failed");
        destroy_buffer(staging);
        return false;
    }
    auto allocate_info = vk_structure<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
    allocate_info.commandPool = upload_pool;
    allocate_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate_info.commandBufferCount = 1U;
    const auto fence_info = vk_structure<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
    bool success = device_table_.vkAllocateCommandBuffers(device_, &allocate_info, &upload_buffer) == VK_SUCCESS &&
                   device_table_.vkCreateFence(device_, &fence_info, nullptr, &upload_fence) == VK_SUCCESS;
    if (success) {
        auto begin_info = vk_structure<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        success = device_table_.vkBeginCommandBuffer(upload_buffer, &begin_info) == VK_SUCCESS;
        VkBufferCopy copy{};
        copy.size = total_bytes;
        if (success) {
            device_table_.vkCmdCopyBuffer(upload_buffer, staging.handle, cube_buffer_.handle, 1U, &copy);
            auto barrier = vk_structure<VkBufferMemoryBarrier2>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2);
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = cube_buffer_.handle;
            barrier.size = total_bytes;
            auto dependency = vk_structure<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
            dependency.bufferMemoryBarrierCount = 1U;
            dependency.pBufferMemoryBarriers = &barrier;
            device_table_.vkCmdPipelineBarrier2(upload_buffer, &dependency);
            success = device_table_.vkEndCommandBuffer(upload_buffer) == VK_SUCCESS;
        }
        if (success) {
            auto command_info = vk_structure<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
            command_info.commandBuffer = upload_buffer;
            auto submit_info = vk_structure<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
            submit_info.commandBufferInfoCount = 1U;
            submit_info.pCommandBufferInfos = &command_info;
            success = device_table_.vkQueueSubmit2(graphics_queue_, 1U, &submit_info, upload_fence) == VK_SUCCESS &&
                      device_table_.vkWaitForFences(device_, 1U, &upload_fence, VK_TRUE,
                                                    std::numeric_limits<std::uint64_t>::max()) == VK_SUCCESS;
        }
    }
    if (upload_fence != VK_NULL_HANDLE) {
        device_table_.vkDestroyFence(device_, upload_fence, nullptr);
    }
    if (upload_pool != VK_NULL_HANDLE) {
        device_table_.vkDestroyCommandPool(device_, upload_pool, nullptr);
    }
    destroy_buffer(staging);
    if (!success) {
        set_error(RendererError::resource_failure, "Cube upload failed");
        return false;
    }
    index_offset_ = vertex_bytes;
    return true;
}

auto Renderer::Impl::upload_mesh(const assets::AssetId& id, const assets::Sha256Digest& digest,
                                 const assets::MeshAsset& mesh) -> GpuUploadResult<GpuMeshHandle> {
    if (!initialized_ || !id.valid() || !valid_mesh_asset(mesh) ||
        meshes_.size() >= std::numeric_limits<std::uint32_t>::max()) {
        return {.error = RendererError::invalid_configuration, .message = "mesh upload arguments are invalid"};
    }
    for (std::size_t index = 0U; index < meshes_.size(); ++index) {
        if (meshes_[index].id != id) {
            continue;
        }
        if (meshes_[index].digest != digest) {
            return {.error = RendererError::resource_conflict,
                    .message = "a different artifact digest is already resident for this mesh AssetId"};
        }
        return {.handle = GpuMeshHandle{owner_token_, static_cast<std::uint32_t>(index), 1U}};
    }
    const auto vertex_bytes = static_cast<VkDeviceSize>(mesh.vertices.size() * sizeof(assets::MeshVertex));
    const auto index_bytes = static_cast<VkDeviceSize>(mesh.indices.size() * sizeof(std::uint32_t));
    if (vertex_bytes > std::numeric_limits<VkDeviceSize>::max() - index_bytes) {
        return {.error = RendererError::resource_failure, .message = "mesh upload byte size overflows"};
    }
    GpuMeshResource resource{.id = id,
                             .digest = digest,
                             .index_offset = vertex_bytes,
                             .index_count = static_cast<std::uint32_t>(mesh.indices.size())};
    const auto total_bytes = vertex_bytes + index_bytes;
    if (!create_buffer({.size = total_bytes,
                        .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                        .memory = {.required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                   .preferred = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT},
                        .mapped = true},
                       resource.buffer)) {
        return {.error = error_, .message = std::string{last_error()}};
    }
    std::memcpy(resource.buffer.allocation.mapped, mesh.vertices.data(), static_cast<std::size_t>(vertex_bytes));
    auto* const index_destination =
        static_cast<std::byte*>(resource.buffer.allocation.mapped) + static_cast<std::ptrdiff_t>(vertex_bytes);
    std::memcpy(index_destination, mesh.indices.data(), static_cast<std::size_t>(index_bytes));
    if (!flush_allocation(resource.buffer.allocation, 0U, total_bytes)) {
        destroy_buffer(resource.buffer);
        return {.error = error_, .message = std::string{last_error()}};
    }
    try {
        meshes_.push_back(resource);
    } catch (const std::bad_alloc&) {
        destroy_buffer(resource.buffer);
        return {.error = RendererError::resource_failure, .message = "mesh resource cache allocation failed"};
    }
    name_object(VK_OBJECT_TYPE_BUFFER, handle_value(meshes_.back().buffer.handle), "m5-mesh-vertex-index-buffer");
    return {.handle = GpuMeshHandle{owner_token_, static_cast<std::uint32_t>(meshes_.size() - 1U), 1U}};
}

auto Renderer::Impl::upload_texture(const assets::AssetId& id, const assets::Sha256Digest& digest,
                                    const assets::TextureAsset& texture) -> GpuUploadResult<GpuTextureHandle> {
    if (!initialized_ || !id.valid() || !valid_texture_asset(texture) ||
        textures_.size() >= std::numeric_limits<std::uint32_t>::max()) {
        return {.error = RendererError::invalid_configuration, .message = "texture upload arguments are invalid"};
    }
    for (std::size_t index = 0U; index < textures_.size(); ++index) {
        if (textures_[index].id != id) {
            continue;
        }
        if (textures_[index].digest != digest) {
            return {.error = RendererError::resource_conflict,
                    .message = "a different artifact digest is already resident for this texture AssetId"};
        }
        return {.handle = GpuTextureHandle{owner_token_, static_cast<std::uint32_t>(index), 1U}};
    }
    Buffer staging{};
    const auto byte_size = static_cast<VkDeviceSize>(texture.rgba8.size());
    if (!create_buffer({.size = byte_size,
                        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        .memory = {.required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                   .preferred = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT},
                        .mapped = true},
                       staging)) {
        return {.error = error_, .message = std::string{last_error()}};
    }
    std::memcpy(staging.allocation.mapped, texture.rgba8.data(), texture.rgba8.size());
    if (!flush_allocation(staging.allocation, 0U, byte_size)) {
        destroy_buffer(staging);
        return {.error = error_, .message = std::string{last_error()}};
    }
    GpuTextureResource resource{.id = id, .digest = digest};
    const auto format =
        texture.colour_space == assets::ColourSpace::srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    auto image_info = vk_structure<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = format;
    image_info.extent = {.width = texture.width, .height = texture.height, .depth = 1U};
    image_info.mipLevels = 1U;
    image_info.arrayLayers = 1U;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (device_table_.vkCreateImage(device_, &image_info, nullptr, &resource.image.handle) != VK_SUCCESS) {
        destroy_buffer(staging);
        return {.error = RendererError::resource_failure, .message = "texture image creation failed"};
    }
    VkMemoryRequirements requirements{};
    device_table_.vkGetImageMemoryRequirements(device_, resource.image.handle, &requirements);
    if (!gpu_allocator_.allocate(
            requirements,
            {.required = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, .preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT}, false,
            resource.image.allocation) ||
        device_table_.vkBindImageMemory(device_, resource.image.handle, resource.image.allocation.memory, 0U) !=
            VK_SUCCESS) {
        destroy_buffer(staging);
        destroy_texture_image(resource.image);
        return {.error = RendererError::resource_failure, .message = "texture memory allocation or binding failed"};
    }
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    auto pool_info = vk_structure<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = queues_.graphics_family;
    bool success = device_table_.vkCreateCommandPool(device_, &pool_info, nullptr, &pool) == VK_SUCCESS;
    if (success) {
        auto allocate_info = vk_structure<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        allocate_info.commandPool = pool;
        allocate_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate_info.commandBufferCount = 1U;
        const auto fence_info = vk_structure<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        success = device_table_.vkAllocateCommandBuffers(device_, &allocate_info, &command) == VK_SUCCESS &&
                  device_table_.vkCreateFence(device_, &fence_info, nullptr, &fence) == VK_SUCCESS;
    }
    if (success) {
        auto begin = vk_structure<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        success = device_table_.vkBeginCommandBuffer(command, &begin) == VK_SUCCESS;
    }
    if (success) {
        auto to_transfer = vk_structure<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
        to_transfer.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        to_transfer.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        to_transfer.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        to_transfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        to_transfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_transfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_transfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_transfer.image = resource.image.handle;
        to_transfer.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                        .baseMipLevel = 0U,
                                        .levelCount = 1U,
                                        .baseArrayLayer = 0U,
                                        .layerCount = 1U};
        auto dependency = vk_structure<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
        dependency.imageMemoryBarrierCount = 1U;
        dependency.pImageMemoryBarriers = &to_transfer;
        device_table_.vkCmdPipelineBarrier2(command, &dependency);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = 0U, .baseArrayLayer = 0U, .layerCount = 1U};
        copy.imageExtent = {.width = texture.width, .height = texture.height, .depth = 1U};
        device_table_.vkCmdCopyBufferToImage(command, staging.handle, resource.image.handle,
                                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1U, &copy);
        auto to_sampled = to_transfer;
        to_sampled.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        to_sampled.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        to_sampled.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        to_sampled.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        to_sampled.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_sampled.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        dependency.pImageMemoryBarriers = &to_sampled;
        device_table_.vkCmdPipelineBarrier2(command, &dependency);
        success = device_table_.vkEndCommandBuffer(command) == VK_SUCCESS;
    }
    if (success) {
        auto command_info = vk_structure<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
        command_info.commandBuffer = command;
        auto submit = vk_structure<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
        submit.commandBufferInfoCount = 1U;
        submit.pCommandBufferInfos = &command_info;
        success = device_table_.vkQueueSubmit2(graphics_queue_, 1U, &submit, fence) == VK_SUCCESS &&
                  device_table_.vkWaitForFences(device_, 1U, &fence, VK_TRUE,
                                                std::numeric_limits<std::uint64_t>::max()) == VK_SUCCESS;
    }
    if (fence != VK_NULL_HANDLE) {
        device_table_.vkDestroyFence(device_, fence, nullptr);
    }
    if (pool != VK_NULL_HANDLE) {
        device_table_.vkDestroyCommandPool(device_, pool, nullptr);
    }
    destroy_buffer(staging);
    if (!success) {
        destroy_texture_image(resource.image);
        return {.error = RendererError::resource_failure, .message = "texture transfer failed"};
    }
    auto view_info = vk_structure<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    view_info.image = resource.image.handle;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = format;
    view_info.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                  .baseMipLevel = 0U,
                                  .levelCount = 1U,
                                  .baseArrayLayer = 0U,
                                  .layerCount = 1U};
    auto sampler_info = vk_structure<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
    sampler_info.magFilter = VK_FILTER_LINEAR;
    sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.minLod = 0.0F;
    sampler_info.maxLod = 0.0F;
    if (device_table_.vkCreateImageView(device_, &view_info, nullptr, &resource.image.view) != VK_SUCCESS ||
        device_table_.vkCreateSampler(device_, &sampler_info, nullptr, &resource.image.sampler) != VK_SUCCESS) {
        destroy_texture_image(resource.image);
        return {.error = RendererError::resource_failure, .message = "texture view or sampler creation failed"};
    }
    try {
        textures_.push_back(resource);
    } catch (const std::bad_alloc&) {
        destroy_texture_image(resource.image);
        return {.error = RendererError::resource_failure, .message = "texture resource cache allocation failed"};
    }
    name_object(VK_OBJECT_TYPE_IMAGE, handle_value(textures_.back().image.handle), "m5-texture-image");
    return {.handle = GpuTextureHandle{owner_token_, static_cast<std::uint32_t>(textures_.size() - 1U), 1U}};
}

auto Renderer::Impl::create_pipeline(const PipelineFormats formats, VkPipeline& output) -> bool {
    const auto vertex_validation = detail::validate_spirv_words(vertex_shader_, assets::max_spirv_bytes_m5);
    const auto fragment_validation = detail::validate_spirv_words(fragment_shader_, assets::max_spirv_bytes_m5);
    if (vertex_validation != detail::SpirvLoadError::none || fragment_validation != detail::SpirvLoadError::none) {
        set_error(RendererError::shader_failure,
                  detail::spirv_load_error_message(
                      vertex_validation != detail::SpirvLoadError::none ? vertex_validation : fragment_validation));
        return false;
    }

    VkShaderModule vertex_module = VK_NULL_HANDLE;
    VkShaderModule fragment_module = VK_NULL_HANDLE;
    auto vertex_info = vk_structure<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    vertex_info.codeSize = vertex_shader_.size() * sizeof(std::uint32_t);
    vertex_info.pCode = vertex_shader_.data();
    auto fragment_info = vk_structure<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    fragment_info.codeSize = fragment_shader_.size() * sizeof(std::uint32_t);
    fragment_info.pCode = fragment_shader_.data();
    bool success = device_table_.vkCreateShaderModule(device_, &vertex_info, nullptr, &vertex_module) == VK_SUCCESS &&
                   device_table_.vkCreateShaderModule(device_, &fragment_info, nullptr, &fragment_module) == VK_SUCCESS;
    if (!success) {
        set_error(RendererError::shader_failure, "Vulkan shader module creation failed");
    }

    std::array<VkPipelineShaderStageCreateInfo, 2U> stages{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_module;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment_module;
    stages[1].pName = "main";
    VkVertexInputBindingDescription binding{};
    binding.binding = 0U;
    binding.stride = sizeof(assets::MeshVertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    std::array<VkVertexInputAttributeDescription, 3U> attributes{};
    attributes[0].location = 0U;
    attributes[0].binding = 0U;
    attributes[0].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributes[0].offset = static_cast<std::uint32_t>(offsetof(assets::MeshVertex, position));
    attributes[1].location = 1U;
    attributes[1].binding = 0U;
    attributes[1].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributes[1].offset = static_cast<std::uint32_t>(offsetof(assets::MeshVertex, normal));
    attributes[2].location = 2U;
    attributes[2].binding = 0U;
    attributes[2].format = VK_FORMAT_R32G32_SFLOAT;
    attributes[2].offset = static_cast<std::uint32_t>(offsetof(assets::MeshVertex, uv));
    auto vertex_input =
        vk_structure<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    vertex_input.vertexBindingDescriptionCount = 1U;
    vertex_input.pVertexBindingDescriptions = &binding;
    vertex_input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
    vertex_input.pVertexAttributeDescriptions = attributes.data();
    auto input_assembly = vk_structure<VkPipelineInputAssemblyStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    auto viewport_state =
        vk_structure<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    viewport_state.viewportCount = 1U;
    viewport_state.scissorCount = 1U;
    auto rasterization = vk_structure<VkPipelineRasterizationStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_BACK_BIT;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0F;
    auto multisampling =
        vk_structure<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    auto depth =
        vk_structure<VkPipelineDepthStencilStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    depth.depthTestEnable = VK_TRUE;
    depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS;
    VkPipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    auto blending =
        vk_structure<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    blending.attachmentCount = 1U;
    blending.pAttachments = &blend_attachment;
    constexpr std::array dynamic_states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    auto dynamic = vk_structure<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamic_states.size());
    dynamic.pDynamicStates = dynamic_states.data();
    auto rendering = vk_structure<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    rendering.colorAttachmentCount = 1U;
    rendering.pColorAttachmentFormats = &formats.colour;
    rendering.depthAttachmentFormat = formats.depth;
    auto pipeline_info = vk_structure<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    pipeline_info.pNext = &rendering;
    pipeline_info.stageCount = static_cast<std::uint32_t>(stages.size());
    pipeline_info.pStages = stages.data();
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisampling;
    pipeline_info.pDepthStencilState = &depth;
    pipeline_info.pColorBlendState = &blending;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout_;
    if (success && device_table_.vkCreateGraphicsPipelines(device_, pipeline_cache_, 1U, &pipeline_info, nullptr,
                                                           &output) != VK_SUCCESS) {
        set_error(RendererError::shader_failure, "Dynamic-rendering graphics pipeline creation failed");
        if (output != VK_NULL_HANDLE) {
            device_table_.vkDestroyPipeline(device_, output, nullptr);
            output = VK_NULL_HANDLE;
        }
        success = false;
    }
    if (fragment_module != VK_NULL_HANDLE) {
        device_table_.vkDestroyShaderModule(device_, fragment_module, nullptr);
    }
    if (vertex_module != VK_NULL_HANDLE) {
        device_table_.vkDestroyShaderModule(device_, vertex_module, nullptr);
    }
    return success;
}

void Renderer::Impl::destroy_swapchain(SwapchainState& state) noexcept {
    if (device_ == VK_NULL_HANDLE) {
        state.images.clear();
        state.handle = VK_NULL_HANDLE;
        return;
    }
    for (auto& image : state.images) {
#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
        if (image.view != VK_NULL_HANDLE && image.depth.handle != VK_NULL_HANDLE &&
            image.depth.view != VK_NULL_HANDLE && image.render_finished != VK_NULL_HANDLE) {
            ++renderer_test_state().observations.image_resource_sets_destroyed;
        }
#endif
        if (image.render_finished != VK_NULL_HANDLE) {
            device_table_.vkDestroySemaphore(device_, image.render_finished, nullptr);
        }
        destroy_depth_image(image.depth);
        if (image.view != VK_NULL_HANDLE) {
            device_table_.vkDestroyImageView(device_, image.view, nullptr);
        }
    }
    state.images.clear();
    if (state.handle != VK_NULL_HANDLE) {
        device_table_.vkDestroySwapchainKHR(device_, state.handle, nullptr);
#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
        ++renderer_test_state().observations.swapchains_destroyed;
#endif
    }
    state.handle = VK_NULL_HANDLE;
}

auto Renderer::Impl::recreate_swapchain(const bool count_recreation) noexcept -> bool {
    try {
        return recreate_swapchain_transaction(count_recreation);
    } catch (const std::bad_alloc&) {
        set_error(RendererError::resource_failure, "CPU allocation failed during swapchain recreation");
    } catch (const std::exception&) {
        set_error(RendererError::internal_failure, "C++ exception during swapchain recreation");
    } catch (...) {
        set_error(RendererError::internal_failure, "Unknown exception during swapchain recreation");
    }
    fatal_ = swapchain_.handle != VK_NULL_HANDLE;
    return false;
}

auto Renderer::Impl::recreate_swapchain_transaction(const bool count_recreation) -> bool {
    const auto platform_state = platform_.state();
    if (!detail::drawable_extent_is_usable(platform_state.framebuffer_extent.width,
                                           platform_state.framebuffer_extent.height)) {
        return true;
    }
    if (device_table_.vkDeviceWaitIdle(device_) != VK_SUCCESS) {
        set_error(RendererError::device_lost, "Device idle wait failed during swapchain recreation");
        fatal_ = true;
        return false;
    }

    VkSurfaceCapabilitiesKHR capabilities{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device_, surface_, &capabilities) != VK_SUCCESS) {
        set_error(RendererError::swapchain_failure, "Failed to query surface capabilities");
        fatal_ = true;
        return false;
    }
    std::uint32_t format_count = 0U;
    std::uint32_t mode_count = 0U;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &format_count, nullptr) != VK_SUCCESS ||
        vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device_, surface_, &mode_count, nullptr) != VK_SUCCESS ||
        format_count == 0U || mode_count == 0U) {
        set_error(RendererError::swapchain_failure, "Surface has no usable formats or present modes");
        fatal_ = true;
        return false;
    }
    std::vector<VkSurfaceFormatKHR> formats(format_count);
    std::vector<VkPresentModeKHR> modes(mode_count);
    static_cast<void>(vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &format_count, formats.data()));
    static_cast<void>(vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device_, surface_, &mode_count, modes.data()));
    const auto format = detail::select_surface_format(formats);
    const auto present_mode = detail::select_present_mode(modes);
    const auto width = static_cast<std::uint32_t>(platform_state.framebuffer_extent.width);
    const auto height = static_cast<std::uint32_t>(platform_state.framebuffer_extent.height);
    const auto extent = detail::select_swapchain_extent(capabilities, width, height);
    if (extent.width == 0U || extent.height == 0U) {
        return true;
    }
    const auto image_count = detail::select_swapchain_image_count(capabilities);
    std::array queue_indices{queues_.graphics_family, queues_.present_family};
    auto swapchain_info = vk_structure<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
    swapchain_info.surface = surface_;
    swapchain_info.minImageCount = image_count;
    swapchain_info.imageFormat = format.format;
    swapchain_info.imageColorSpace = format.colorSpace;
    swapchain_info.imageExtent = extent;
    swapchain_info.imageArrayLayers = 1U;
    swapchain_info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    swapchain_info.imageSharingMode = queues_.combined() ? VK_SHARING_MODE_EXCLUSIVE : VK_SHARING_MODE_CONCURRENT;
    swapchain_info.queueFamilyIndexCount = queues_.combined() ? 0U : 2U;
    swapchain_info.pQueueFamilyIndices = queues_.combined() ? nullptr : queue_indices.data();
    swapchain_info.preTransform = capabilities.currentTransform;
    swapchain_info.compositeAlpha = detail::select_composite_alpha(capabilities.supportedCompositeAlpha);
    swapchain_info.presentMode = present_mode;
    swapchain_info.clipped = VK_TRUE;
    swapchain_info.oldSwapchain = swapchain_.handle;
    SwapchainState candidate{&cpu_resource_};
    candidate.format = format.format;
    candidate.colour_space = format.colorSpace;
    candidate.present_mode = present_mode;
    candidate.extent = extent;
    candidate.source_width = width;
    candidate.source_height = height;
    if (device_table_.vkCreateSwapchainKHR(device_, &swapchain_info, nullptr, &candidate.handle) != VK_SUCCESS) {
        set_error(RendererError::swapchain_failure, "vkCreateSwapchainKHR failed");
        fatal_ = swapchain_.handle != VK_NULL_HANDLE;
        return false;
    }
#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
    ++renderer_test_state().observations.swapchains_created;
#endif
    VkPipeline new_pipeline = VK_NULL_HANDLE;
    bool owns_new_pipeline = false;
    auto candidate_cleanup = make_scope_exit([this, &candidate, &new_pipeline, &owns_new_pipeline]() noexcept {
        if (owns_new_pipeline && new_pipeline != VK_NULL_HANDLE) {
            device_table_.vkDestroyPipeline(device_, new_pipeline, nullptr);
        }
        destroy_swapchain(candidate);
    });
    name_object(VK_OBJECT_TYPE_SWAPCHAIN_KHR, handle_value(candidate.handle), "main-swapchain");
    std::uint32_t actual_count = 0U;
    if (device_table_.vkGetSwapchainImagesKHR(device_, candidate.handle, &actual_count, nullptr) != VK_SUCCESS ||
        actual_count == 0U) {
        set_error(RendererError::swapchain_failure, "Failed to enumerate swapchain images");
        fatal_ = true;
        return false;
    }
#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
    recreation_allocation_checkpoint(detail::testing::RecreationAllocationPoint::swapchain_image_handles);
#endif
    std::vector<VkImage> handles(actual_count);
    if (device_table_.vkGetSwapchainImagesKHR(device_, candidate.handle, &actual_count, handles.data()) != VK_SUCCESS) {
        set_error(RendererError::swapchain_failure, "Failed to read swapchain images");
        fatal_ = true;
        return false;
    }
#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
    recreation_allocation_checkpoint(detail::testing::RecreationAllocationPoint::swapchain_image_storage);
#endif
    candidate.images.resize(actual_count);
    const auto semaphore_info = vk_structure<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
    for (std::uint32_t index = 0U; index < actual_count; ++index) {
        auto& image = candidate.images[index];
        image.handle = handles[index];
        auto view_info = vk_structure<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
        view_info.image = image.handle;
        view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_info.format = format.format;
        view_info.components = {.r = VK_COMPONENT_SWIZZLE_IDENTITY,
                                .g = VK_COMPONENT_SWIZZLE_IDENTITY,
                                .b = VK_COMPONENT_SWIZZLE_IDENTITY,
                                .a = VK_COMPONENT_SWIZZLE_IDENTITY};
        view_info.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                      .baseMipLevel = 0U,
                                      .levelCount = 1U,
                                      .baseArrayLayer = 0U,
                                      .layerCount = 1U};
        if (device_table_.vkCreateImageView(device_, &view_info, nullptr, &image.view) != VK_SUCCESS ||
            !create_depth_image(extent, depth_format_, image.depth) ||
            device_table_.vkCreateSemaphore(device_, &semaphore_info, nullptr, &image.render_finished) != VK_SUCCESS) {
            set_error(RendererError::swapchain_failure, "Swapchain dependent resource creation failed");
            fatal_ = true;
            return false;
        }
#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
        ++renderer_test_state().observations.image_resource_sets_created;
#endif
        name_object(VK_OBJECT_TYPE_IMAGE, handle_value(image.handle), "swapchain-image");
        name_object(VK_OBJECT_TYPE_IMAGE_VIEW, handle_value(image.view), "swapchain-image-view");
        name_object(VK_OBJECT_TYPE_IMAGE, handle_value(image.depth.handle), "swapchain-depth-image");
        name_object(VK_OBJECT_TYPE_IMAGE_VIEW, handle_value(image.depth.view), "swapchain-depth-view");
        name_object(VK_OBJECT_TYPE_SEMAPHORE, handle_value(image.render_finished), "swapchain-image-render-finished");
    }

    const auto format_changed = pipeline_ == VK_NULL_HANDLE || pipeline_colour_format_ != format.format ||
                                pipeline_depth_format_ != depth_format_;
    if (format_changed && !create_pipeline({.colour = format.format, .depth = depth_format_}, new_pipeline)) {
        fatal_ = true;
        return false;
    }
    owns_new_pipeline = format_changed;

    swap_swapchain_states(swapchain_, candidate);
    if (format_changed) {
        const auto old_pipeline = pipeline_;
        pipeline_ = new_pipeline;
        owns_new_pipeline = false;
        new_pipeline = VK_NULL_HANDLE;
        if (old_pipeline != VK_NULL_HANDLE) {
            device_table_.vkDestroyPipeline(device_, old_pipeline, nullptr);
        }
        name_object(VK_OBJECT_TYPE_PIPELINE, handle_value(pipeline_), "m4-cube-pipeline");
        pipeline_colour_format_ = format.format;
        pipeline_depth_format_ = depth_format_;
    }
    info_.surface_format = static_cast<std::uint32_t>(format.format);
    info_.present_mode = static_cast<std::uint32_t>(present_mode);
    info_.swapchain_image_count = actual_count;
    if (count_recreation && statistics_.swapchain_recreations != std::numeric_limits<std::uint64_t>::max()) {
        ++statistics_.swapchain_recreations;
    }
    return true;
}

auto Renderer::Impl::recover_surface() noexcept -> bool {
    if (device_table_.vkDeviceWaitIdle(device_) != VK_SUCCESS) {
        set_error(RendererError::device_lost, "Device idle failed during surface recovery");
        return false;
    }
    destroy_swapchain(swapchain_);
    if (surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (platform_.vulkan_surface_capability().create_surface(instance_, &surface_) != VK_SUCCESS) {
        set_error(RendererError::surface_failure, "GLFW surface recreation failed");
        return false;
    }
    VkBool32 presentation = VK_FALSE;
    if (vkGetPhysicalDeviceSurfaceSupportKHR(physical_device_, queues_.present_family, surface_, &presentation) !=
            VK_SUCCESS ||
        presentation != VK_TRUE) {
        set_error(RendererError::surface_failure, "Existing presentation queue cannot use the recreated surface");
        return false;
    }
    return recreate_swapchain(true);
}

auto Renderer::Impl::initialize() -> RendererError {
    if (vertex_shader_.empty() || fragment_shader_.empty() || vertex_shader_.front() != 0x07230203U ||
        fragment_shader_.front() != 0x07230203U) {
        set_error(RendererError::invalid_configuration, "Cooked vertex and fragment SPIR-V assets are required");
        return error_;
    }
    if (!create_instance() || !select_physical_device() || !create_device() || !create_pipeline_cache_and_layouts() ||
        !create_frame_resources() || !recreate_swapchain(false)) {
        return error_;
    }
    initialized_ = true;
    log(logging::LogSeverity::info, "Vulkan 1.3 renderer initialized");
    return RendererError::none;
}

auto Renderer::Impl::update_camera(FrameContext& frame, const CameraMatrices& camera) noexcept -> bool {
    if (!detail::camera_matrices_are_finite(camera)) {
        set_error(RendererError::invalid_configuration, "Camera matrices must contain only finite values");
        return false;
    }
    const auto view_projection = detail::compose_camera_view_projection(camera);
    std::memcpy(frame.camera_buffer.allocation.mapped, view_projection.elements.data(), sizeof(Matrix4));
    if (!flush_allocation(frame.camera_buffer.allocation, 0U, sizeof(Matrix4))) {
        set_error(RendererError::resource_failure, "Camera uniform flush failed");
        return false;
    }
    return true;
}

auto Renderer::Impl::record_frame(FrameContext& frame, SwapchainImage& image, const std::uint32_t,
                                  const FrameInput& input) noexcept -> bool {
    if (!input.mesh.valid() || input.mesh.owner_token_ != owner_token_ || input.mesh.generation_ != 1U ||
        input.mesh.index_ >= meshes_.size()) {
        set_error(RendererError::invalid_handle, "FrameInput contains an invalid, stale, or wrong-renderer mesh");
        return false;
    }
    if (!input.texture.valid() || input.texture.owner_token_ != owner_token_ || input.texture.generation_ != 1U ||
        input.texture.index_ >= textures_.size()) {
        set_error(RendererError::invalid_handle, "FrameInput contains an invalid, stale, or wrong-renderer texture");
        return false;
    }
    const auto& mesh = meshes_[input.mesh.index_];
    const auto& texture = textures_[input.texture.index_];
    VkDescriptorImageInfo texture_info{};
    texture_info.sampler = texture.image.sampler;
    texture_info.imageView = texture.image.view;
    texture_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    auto texture_write = vk_structure<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    texture_write.dstSet = frame.descriptor_set;
    texture_write.dstBinding = 1U;
    texture_write.descriptorCount = 1U;
    texture_write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    texture_write.pImageInfo = &texture_info;
    device_table_.vkUpdateDescriptorSets(device_, 1U, &texture_write, 0U, nullptr);
    auto begin_info = vk_structure<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (device_table_.vkBeginCommandBuffer(frame.command_buffer, &begin_info) != VK_SUCCESS) {
        set_error(RendererError::internal_failure, "vkBeginCommandBuffer failed");
        return false;
    }
    auto colour_to_attachment = vk_structure<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    colour_to_attachment.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
    colour_to_attachment.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    colour_to_attachment.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    colour_to_attachment.oldLayout = image.initialized ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED;
    colour_to_attachment.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour_to_attachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    colour_to_attachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    colour_to_attachment.image = image.handle;
    colour_to_attachment.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                             .baseMipLevel = 0U,
                                             .levelCount = 1U,
                                             .baseArrayLayer = 0U,
                                             .layerCount = 1U};
    auto depth_to_attachment = vk_structure<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    depth_to_attachment.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
    depth_to_attachment.dstStageMask =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    depth_to_attachment.dstAccessMask =
        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    depth_to_attachment.oldLayout =
        image.depth.initialized ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
    depth_to_attachment.newLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth_to_attachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    depth_to_attachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    depth_to_attachment.image = image.depth.handle;
    depth_to_attachment.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
                                            .baseMipLevel = 0U,
                                            .levelCount = 1U,
                                            .baseArrayLayer = 0U,
                                            .layerCount = 1U};
    const std::array initial_barriers{colour_to_attachment, depth_to_attachment};
    auto initial_dependency = vk_structure<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    initial_dependency.imageMemoryBarrierCount = static_cast<std::uint32_t>(initial_barriers.size());
    initial_dependency.pImageMemoryBarriers = initial_barriers.data();
    device_table_.vkCmdPipelineBarrier2(frame.command_buffer, &initial_dependency);

    const VkClearValue colour_clear{.color = {{0.02F, 0.03F, 0.07F, 1.0F}}};
    const VkClearValue depth_clear{.depthStencil = {.depth = 1.0F, .stencil = 0U}};
    auto colour_attachment = vk_structure<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    colour_attachment.imageView = image.view;
    colour_attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colour_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colour_attachment.clearValue = colour_clear;
    auto depth_attachment = vk_structure<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    depth_attachment.imageView = image.depth.view;
    depth_attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_attachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_attachment.clearValue = depth_clear;
    auto rendering_info = vk_structure<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    rendering_info.renderArea = {.offset = {.x = 0, .y = 0}, .extent = swapchain_.extent};
    rendering_info.layerCount = 1U;
    rendering_info.colorAttachmentCount = 1U;
    rendering_info.pColorAttachments = &colour_attachment;
    rendering_info.pDepthAttachment = &depth_attachment;
    device_table_.vkCmdBeginRendering(frame.command_buffer, &rendering_info);
    device_table_.vkCmdBindPipeline(frame.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    const VkViewport viewport{
        .x = 0.0F,
        .y = static_cast<float>(swapchain_.extent.height),
        .width = static_cast<float>(swapchain_.extent.width),
        .height = -static_cast<float>(swapchain_.extent.height),
        .minDepth = 0.0F,
        .maxDepth = 1.0F,
    };
    const VkRect2D scissor{.offset = {.x = 0, .y = 0}, .extent = swapchain_.extent};
    device_table_.vkCmdSetViewport(frame.command_buffer, 0U, 1U, &viewport);
    device_table_.vkCmdSetScissor(frame.command_buffer, 0U, 1U, &scissor);
    constexpr VkDeviceSize vertex_offset = 0U;
    device_table_.vkCmdBindVertexBuffers(frame.command_buffer, 0U, 1U, &mesh.buffer.handle, &vertex_offset);
    device_table_.vkCmdBindIndexBuffer(frame.command_buffer, mesh.buffer.handle, mesh.index_offset,
                                       VK_INDEX_TYPE_UINT32);
    device_table_.vkCmdBindDescriptorSets(frame.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0U,
                                          1U, &frame.descriptor_set, 0U, nullptr);
    device_table_.vkCmdDrawIndexed(frame.command_buffer, mesh.index_count, 1U, 0U, 0, 0U);
    device_table_.vkCmdEndRendering(frame.command_buffer);

    auto colour_to_present = vk_structure<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    colour_to_present.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    colour_to_present.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    colour_to_present.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    colour_to_present.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour_to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    colour_to_present.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    colour_to_present.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    colour_to_present.image = image.handle;
    colour_to_present.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                          .baseMipLevel = 0U,
                                          .levelCount = 1U,
                                          .baseArrayLayer = 0U,
                                          .layerCount = 1U};
    auto present_dependency = vk_structure<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    present_dependency.imageMemoryBarrierCount = 1U;
    present_dependency.pImageMemoryBarriers = &colour_to_present;
    device_table_.vkCmdPipelineBarrier2(frame.command_buffer, &present_dependency);
    if (device_table_.vkEndCommandBuffer(frame.command_buffer) != VK_SUCCESS) {
        set_error(RendererError::internal_failure, "vkEndCommandBuffer failed");
        return false;
    }
    image.initialized = true;
    image.depth.initialized = true;
    return true;
}

auto Renderer::Impl::render(const FrameInput& input) noexcept -> FrameResult {
    if (!initialized_ || fatal_) {
        return {.disposition = FrameDisposition::fatal_error,
                .error = error_ == RendererError::none ? RendererError::internal_failure : error_};
    }
    const auto platform_state = platform_.state();
    if (platform_state.suspended()) {
        return {.disposition = FrameDisposition::suspended};
    }
    const auto width = static_cast<std::uint32_t>(platform_state.framebuffer_extent.width);
    const auto height = static_cast<std::uint32_t>(platform_state.framebuffer_extent.height);
    bool recreated = false;
#if defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
    const auto forced_recreation = consume_forced_recreation();
#else
    constexpr auto forced_recreation = false;
#endif
    if (forced_recreation || swapchain_.handle == VK_NULL_HANDLE || width != swapchain_.source_width ||
        height != swapchain_.source_height) {
        if (!recreate_swapchain(true)) {
            return {.disposition = FrameDisposition::fatal_error, .error = error_};
        }
        recreated = true;
    }
    if (swapchain_.handle == VK_NULL_HANDLE) {
        return {.disposition = FrameDisposition::suspended};
    }

    auto& frame = frames_[frame_slot_];
    const auto maximum_wait = std::numeric_limits<std::uint64_t>::max();
    auto result = device_table_.vkWaitForFences(device_, 1U, &frame.fence, VK_TRUE, maximum_wait);
    if (result != VK_SUCCESS) {
        set_error(result == VK_ERROR_DEVICE_LOST ? RendererError::device_lost : RendererError::internal_failure,
                  "Frame fence wait failed");
        fatal_ = true;
        return {.disposition = FrameDisposition::fatal_error, .error = error_};
    }

    std::uint32_t image_index = 0U;
    result = device_table_.vkAcquireNextImageKHR(device_, swapchain_.handle, maximum_wait, frame.image_acquired,
                                                 VK_NULL_HANDLE, &image_index);
    const auto acquire_class = detail::classify_presentation_result(result);
    const auto acquire_action = detail::select_presentation_action(acquire_class, surface_recovery_attempted_);
    if (acquire_action == detail::PresentationAction::recreate) {
        if (!recreate_swapchain(true)) {
            return {.disposition = FrameDisposition::fatal_error, .error = error_};
        }
        return {.disposition = FrameDisposition::recreated_without_presentation, .swapchain_recreated = true};
    }
    if (acquire_action == detail::PresentationAction::recover_surface) {
        surface_recovery_attempted_ = true;
        if (!recover_surface()) {
            fatal_ = true;
            return {.disposition = FrameDisposition::fatal_error, .error = error_};
        }
        return {.disposition = FrameDisposition::recreated_without_presentation, .swapchain_recreated = true};
    }
    if (acquire_action == detail::PresentationAction::fatal_surface ||
        acquire_action == detail::PresentationAction::fatal_device ||
        acquire_action == detail::PresentationAction::fatal_swapchain) {
        const auto error = acquire_action == detail::PresentationAction::fatal_surface ? RendererError::surface_failure
                           : acquire_action == detail::PresentationAction::fatal_device
                               ? RendererError::device_lost
                               : RendererError::swapchain_failure;
        set_error(error, "Swapchain image acquisition failed");
        fatal_ = true;
        return {.disposition = FrameDisposition::fatal_error, .error = error_};
    }
    const auto acquired_suboptimal = acquire_action == detail::PresentationAction::proceed_and_recreate;
    if (image_index >= swapchain_.images.size()) {
        set_error(RendererError::internal_failure, "Driver returned an out-of-range swapchain image index");
        fatal_ = true;
        return {.disposition = FrameDisposition::fatal_error, .error = error_};
    }
    auto& image = swapchain_.images[image_index];
    const auto image_fence = detail::image_fence_to_wait(image.in_flight, frame.fence);
    if (image_fence != VK_NULL_HANDLE &&
        device_table_.vkWaitForFences(device_, 1U, &image_fence, VK_TRUE, maximum_wait) != VK_SUCCESS) {
        set_error(RendererError::internal_failure, "Acquired image fence wait failed");
        fatal_ = true;
        return {.disposition = FrameDisposition::fatal_error, .error = error_};
    }
    if (device_table_.vkResetCommandPool(device_, frame.command_pool, 0U) != VK_SUCCESS ||
        !update_camera(frame, input.camera) || !record_frame(frame, image, image_index, input) ||
        device_table_.vkResetFences(device_, 1U, &frame.fence) != VK_SUCCESS) {
        fatal_ = true;
        return {.disposition = FrameDisposition::fatal_error, .error = error_};
    }

    auto wait_info = vk_structure<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    wait_info.semaphore = frame.image_acquired;
    wait_info.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    auto command_info = vk_structure<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    command_info.commandBuffer = frame.command_buffer;
    auto signal_info = vk_structure<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    signal_info.semaphore = image.render_finished;
    signal_info.stageMask = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;
    auto submit_info = vk_structure<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    submit_info.waitSemaphoreInfoCount = 1U;
    submit_info.pWaitSemaphoreInfos = &wait_info;
    submit_info.commandBufferInfoCount = 1U;
    submit_info.pCommandBufferInfos = &command_info;
    submit_info.signalSemaphoreInfoCount = 1U;
    submit_info.pSignalSemaphoreInfos = &signal_info;
    result = device_table_.vkQueueSubmit2(graphics_queue_, 1U, &submit_info, frame.fence);
    if (result != VK_SUCCESS) {
        set_error(result == VK_ERROR_DEVICE_LOST ? RendererError::device_lost : RendererError::internal_failure,
                  "Graphics queue submission failed");
        fatal_ = true;
        return {.disposition = FrameDisposition::fatal_error, .error = error_};
    }
    image.in_flight = frame.fence;
    if (statistics_.submitted_frames != std::numeric_limits<std::uint64_t>::max()) {
        ++statistics_.submitted_frames;
    }
    frame_slot_ = (frame_slot_ + 1U) % frame_slot_count;

    auto present_info = vk_structure<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
    present_info.waitSemaphoreCount = 1U;
    present_info.pWaitSemaphores = &image.render_finished;
    present_info.swapchainCount = 1U;
    present_info.pSwapchains = &swapchain_.handle;
    present_info.pImageIndices = &image_index;
    result = device_table_.vkQueuePresentKHR(present_queue_, &present_info);
    const auto present_class = detail::classify_presentation_result(result);
    const auto present_action = detail::select_presentation_action(present_class, surface_recovery_attempted_);
    if (present_action == detail::PresentationAction::proceed ||
        present_action == detail::PresentationAction::proceed_and_recreate) {
        if (statistics_.presented_frames != std::numeric_limits<std::uint64_t>::max()) {
            ++statistics_.presented_frames;
        }
        surface_recovery_attempted_ = false;
    }
    if (present_action == detail::PresentationAction::recover_surface) {
        surface_recovery_attempted_ = true;
        if (!recover_surface()) {
            fatal_ = true;
            return {.disposition = FrameDisposition::fatal_error, .error = error_};
        }
        return {.disposition = FrameDisposition::recreated_without_presentation, .swapchain_recreated = true};
    }
    if (present_action == detail::PresentationAction::fatal_surface ||
        present_action == detail::PresentationAction::fatal_device ||
        present_action == detail::PresentationAction::fatal_swapchain) {
        const auto error = present_action == detail::PresentationAction::fatal_surface ? RendererError::surface_failure
                           : present_action == detail::PresentationAction::fatal_device
                               ? RendererError::device_lost
                               : RendererError::swapchain_failure;
        set_error(error, "Swapchain presentation failed");
        fatal_ = true;
        return {.disposition = FrameDisposition::fatal_error, .error = error_};
    }
    if (acquired_suboptimal || present_action == detail::PresentationAction::proceed_and_recreate ||
        present_action == detail::PresentationAction::recreate) {
        if (!recreate_swapchain(true)) {
            return {.disposition = FrameDisposition::fatal_error, .error = error_};
        }
        recreated = true;
    }
    return {.disposition = present_action == detail::PresentationAction::recreate
                               ? FrameDisposition::recreated_without_presentation
                               : FrameDisposition::presented,
            .swapchain_recreated = recreated};
}

void Renderer::Impl::shutdown() noexcept {
    if (device_ != VK_NULL_HANDLE) {
        static_cast<void>(device_table_.vkDeviceWaitIdle(device_));
        destroy_swapchain(swapchain_);
        if (pipeline_ != VK_NULL_HANDLE) {
            device_table_.vkDestroyPipeline(device_, pipeline_, nullptr);
            pipeline_ = VK_NULL_HANDLE;
        }
        for (auto& texture : textures_) {
            destroy_texture_image(texture.image);
        }
        textures_.clear();
        for (auto& mesh : meshes_) {
            destroy_buffer(mesh.buffer);
        }
        meshes_.clear();
        destroy_buffer(cube_buffer_);
        for (auto& frame : frames_) {
            destroy_buffer(frame.camera_buffer);
            if (frame.image_acquired != VK_NULL_HANDLE) {
                device_table_.vkDestroySemaphore(device_, frame.image_acquired, nullptr);
            }
            if (frame.fence != VK_NULL_HANDLE) {
                device_table_.vkDestroyFence(device_, frame.fence, nullptr);
            }
            if (frame.command_pool != VK_NULL_HANDLE) {
                device_table_.vkDestroyCommandPool(device_, frame.command_pool, nullptr);
            }
            frame = {};
        }
        if (descriptor_pool_ != VK_NULL_HANDLE) {
            device_table_.vkDestroyDescriptorPool(device_, descriptor_pool_, nullptr);
        }
        if (pipeline_layout_ != VK_NULL_HANDLE) {
            device_table_.vkDestroyPipelineLayout(device_, pipeline_layout_, nullptr);
        }
        if (descriptor_set_layout_ != VK_NULL_HANDLE) {
            device_table_.vkDestroyDescriptorSetLayout(device_, descriptor_set_layout_, nullptr);
        }
        if (pipeline_cache_ != VK_NULL_HANDLE) {
            device_table_.vkDestroyPipelineCache(device_, pipeline_cache_, nullptr);
        }
        device_table_.vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (surface_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (debug_messenger_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE) {
        vkDestroyDebugUtilsMessengerEXT(instance_, debug_messenger_, nullptr);
        debug_messenger_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
    initialized_ = false;
}

Renderer::Renderer(std::unique_ptr<Impl> implementation) noexcept : implementation_(std::move(implementation)) {}

Renderer::~Renderer() = default;

auto make_m4_smoke_camera(const float aspect_ratio) noexcept -> CameraMatrices {
    if (!std::isfinite(aspect_ratio) || aspect_ratio <= 0.0F) {
        return {};
    }
    const auto view = glm::lookAtRH(glm::vec3{1.8F, 1.4F, 1.8F}, glm::vec3{0.0F}, glm::vec3{0.0F, 1.0F, 0.0F});
    const auto projection = glm::perspectiveRH_ZO(glm::radians(50.0F), aspect_ratio, 0.1F, 100.0F);
    CameraMatrices result{};
    std::memcpy(result.view.elements.data(), glm::value_ptr(view), sizeof(Matrix4));
    std::memcpy(result.projection.elements.data(), glm::value_ptr(projection), sizeof(Matrix4));
    return result;
}

auto Renderer::render(const FrameInput& input) noexcept -> FrameResult {
    if (implementation_ == nullptr) {
        return {.disposition = FrameDisposition::fatal_error, .error = RendererError::internal_failure};
    }
    return implementation_->render(input);
}

auto Renderer::upload_mesh(const assets::AssetId& id, const assets::Sha256Digest& digest,
                           const assets::MeshAsset& mesh) -> GpuUploadResult<GpuMeshHandle> {
    if (implementation_ == nullptr) {
        return {.error = RendererError::internal_failure, .message = "Renderer is unavailable"};
    }
    return implementation_->upload_mesh(id, digest, mesh);
}

auto Renderer::upload_texture(const assets::AssetId& id, const assets::Sha256Digest& digest,
                              const assets::TextureAsset& texture) -> GpuUploadResult<GpuTextureHandle> {
    if (implementation_ == nullptr) {
        return {.error = RendererError::internal_failure, .message = "Renderer is unavailable"};
    }
    return implementation_->upload_texture(id, digest, texture);
}

auto Renderer::statistics() const noexcept -> RendererStatistics {
    return implementation_ == nullptr ? RendererStatistics{} : implementation_->statistics();
}

auto Renderer::info() const noexcept -> RendererInfo {
    return implementation_ == nullptr ? RendererInfo{} : implementation_->info();
}

auto Renderer::last_error() const noexcept -> std::string_view {
    return implementation_ == nullptr ? std::string_view{"Renderer is unavailable"} : implementation_->last_error();
}

void Renderer::shutdown() noexcept {
    if (implementation_ != nullptr) {
        implementation_->shutdown();
    }
}

auto create_renderer(RendererCreateInfo create_info) -> RendererCreateResult {
    const auto maximum_shader_words = assets::max_spirv_bytes_m5 / sizeof(std::uint32_t);
    if (create_info.shaders.vertex.size() > maximum_shader_words ||
        create_info.shaders.fragment.size() > maximum_shader_words) {
        return {.error = RendererError::shader_failure, .message = "SPIR-V exceeds the M5 runtime size limit"};
    }
    try {
        auto implementation = std::make_unique<Renderer::Impl>(create_info);
        const auto error = implementation->initialize();
        if (error != RendererError::none) {
            return {.error = error, .message = std::string{implementation->last_error()}};
        }
        return {.renderer = std::unique_ptr<Renderer>{new Renderer{std::move(implementation)}}};
    } catch (const std::bad_alloc&) {
        return {.error = RendererError::resource_failure, .message = "Renderer initialization allocation failed"};
    } catch (const std::exception& exception) {
        return {.error = RendererError::internal_failure, .message = exception.what()};
    }
}

} // namespace arpg::renderer
