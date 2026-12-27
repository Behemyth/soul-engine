export module synodic.soul.raster.backend.vulkan:backend;

import std;
import vulkan;
import synodic.periapsis;

import synodic.soul.core;
import synodic.soul.raster;
import synodic.soul.scheduler;
import synodic.soul.window;
import :swapchain;
import :surface;
import :command_pool;
import :command_buffer;
import :physical_device;
import :device;
import :queue;
import :instance;
import :subpass;
import :pipeline;
import :render_pass;
import :semaphore;
import :framebuffer;
import :allocator;
import :bindless_layout;
import :texture_heap;
import :sampler_heap;
import :gpu_allocator;
import :frame_allocator;
import :dispatch;

// Simple ID types to replace Entity for resource management
export using SurfaceId = std::uint64_t;
export using PassId = std::uint64_t;
export using SubPassId = std::uint64_t;
export using BufferId = std::uint64_t;
export using VulkanTargetId = std::uint64_t;

// The allocator retains ownership of the image and view.
export struct VulkanSuppliedTarget {
	vk::Device device;
	vk::Image image;
	vk::ImageView view;
	vk::Extent2D extent;
	vk::Format format;
};

// GPU buffer data holding Vulkan buffer resources
export struct BufferData {
	vk::Buffer buffer = nullptr;
	VmaAllocationHandle allocation = nullptr;
	std::size_t size = 0;
	BufferUsage usage = BufferUsage::None;
	BufferMemory memory = BufferMemory::DeviceLocal;
	void* mappedPtr = nullptr;  // Non-null if persistently mapped
	GPUDeviceAddress gpuAddress = InvalidGPUAddress;  // For bindless / BDA access
	
	BufferData() = default;
	~BufferData() = default;
	
	BufferData(const BufferData&) = delete;
	BufferData(BufferData&& other) noexcept :
		buffer(other.buffer),
		allocation(other.allocation),
		size(other.size),
		usage(other.usage),
		memory(other.memory),
		mappedPtr(other.mappedPtr),
		gpuAddress(other.gpuAddress)
	{
		other.buffer = nullptr;
		other.allocation = nullptr;
		other.mappedPtr = nullptr;
		other.gpuAddress = InvalidGPUAddress;
	}
	
	BufferData& operator=(const BufferData&) = delete;
	BufferData& operator=(BufferData&& other) noexcept {
		if (this != &other) {
			buffer = other.buffer;
			allocation = other.allocation;
			size = other.size;
			usage = other.usage;
			memory = other.memory;
			mappedPtr = other.mappedPtr;
			gpuAddress = other.gpuAddress;
			other.buffer = nullptr;
			other.allocation = nullptr;
			other.mappedPtr = nullptr;
			other.gpuAddress = InvalidGPUAddress;
		}
		return *this;
	}
	
	[[nodiscard]] bool IsValid() const { return buffer != nullptr; }
};

// Depth buffer resources
export struct DepthBuffer {
	vk::Image image = nullptr;
	vk::ImageView view = nullptr;
	VmaAllocationHandle allocation = nullptr;
	vk::Format format = vk::Format::eD32Sfloat;  // D32 for best precision
	peri::math::Vec2<std::uint32_t> size = {0, 0};
	
	DepthBuffer() = default;
	~DepthBuffer() = default;
	
	DepthBuffer(const DepthBuffer&) = delete;
	DepthBuffer(DepthBuffer&& other) noexcept :
		image(other.image),
		view(other.view),
		allocation(other.allocation),
		format(other.format),
		size(other.size)
	{
		other.image = nullptr;
		other.view = nullptr;
		other.allocation = nullptr;
	}
	
	DepthBuffer& operator=(const DepthBuffer&) = delete;
	DepthBuffer& operator=(DepthBuffer&& other) noexcept {
		if (this != &other) {
			image = other.image;
			view = other.view;
			allocation = other.allocation;
			format = other.format;
			size = other.size;
			other.image = nullptr;
			other.view = nullptr;
			other.allocation = nullptr;
		}
		return *this;
	}
	
	[[nodiscard]] bool IsValid() const { return image && view; }
};

// Frame synchronization data for each frame in flight
// Uses timeline semaphores for CPU-GPU synchronization and binary semaphores for swapchain operations
export template<SchedulerBackend SchedulerType>
struct FrameData {
	std::optional<VulkanSemaphore> imageAvailableSemaphore;  // Binary - for swapchain acquire
	std::optional<VulkanSemaphore> renderFinishedSemaphore;  // Binary - for swapchain present
	std::optional<VulkanTimelineSemaphore> frameTimeline;    // Timeline - for CPU-GPU frame sync
	std::uint64_t timelineValue = 0;                          // Current timeline value for this frame
	std::optional<VulkanCommandBuffer> commandBuffer;
	bool readyToPresent = false;  // True if frame was successfully rendered

	FrameData() = default;
	~FrameData() = default;

	FrameData(const FrameData&) = delete;
	FrameData(FrameData&&) noexcept = default;

	FrameData& operator=(const FrameData&) = delete;
	FrameData& operator=(FrameData&&) noexcept = default;
};

// Surface data holding all surface-related Vulkan resources
export template<SchedulerBackend SchedulerType>
struct SurfaceData {
	VulkanSurface surface;
	std::optional<VulkanSwapChain<SchedulerType>> swapChain;
	std::vector<FrameData<SchedulerType>> frames;  // Per frame-in-flight sync resources
	std::vector<VulkanFrameBuffer<SchedulerType>> swapchainFramebuffers;  // Per swapchain image framebuffers
	DepthBuffer depthBuffer;  // Shared depth buffer for all swapchain images
	peri::math::Vec2<std::uint32_t> size;
	bool needsSwapchainRecreation = false;
	std::uint32_t currentAcquiredImageIndex = 0;  // Index of acquired swapchain image for multi-pass
	bool frameAcquired = false;  // True if swapchain image was acquired this frame

	SurfaceData(VulkanSurface&& surf, peri::math::Vec2<std::uint32_t> surfaceSize) :
		surface(std::move(surf)),
		size(surfaceSize) {}

	~SurfaceData() = default;

	SurfaceData(const SurfaceData&) = delete;
	SurfaceData(SurfaceData&&) noexcept = default;

	SurfaceData& operator=(const SurfaceData&) = delete;
	SurfaceData& operator=(SurfaceData&&) noexcept = default;
};

// Render pass data holding all pass-related resources
export template<SchedulerBackend SchedulerType>
struct RenderPassData {
	std::vector<vk::AttachmentDescription2KHR> attachments;
	std::vector<VulkanSubPass> subPasses;
	std::vector<vk::SubpassDependency2KHR> dependencies;
	std::vector<VulkanPipeline> pipelines;
	std::optional<VulkanRenderPass<SchedulerType>> renderPass;
	std::vector<SurfaceId> attachedSurfaces;

	RenderPassData() = default;
	~RenderPassData() = default;

	RenderPassData(const RenderPassData&) = delete;
	RenderPassData(RenderPassData&&) noexcept = default;

	RenderPassData& operator=(const RenderPassData&) = delete;
	RenderPassData& operator=(RenderPassData&&) noexcept = default;
};

template<SchedulerBackend SchedulerType>
struct VulkanTargetData {
	vk::Device device;
	VulkanAllocator* allocator;
	VulkanSuppliedTarget target;
	PassId passId;
	std::shared_ptr<RenderTargetLeases> leases;
	std::uint64_t generation;
	std::uint32_t image;
	std::optional<RenderTargetLeases::Attachment> attachment;
	DepthBuffer depth;
	std::optional<VulkanFrameBuffer<SchedulerType>> framebuffer;

	VulkanTargetData(vk::Device deviceIn, VulkanAllocator& allocatorIn,
		const VulkanSuppliedTarget& targetIn, PassId passIdIn,
		std::shared_ptr<RenderTargetLeases> leasesIn, const RenderTargetLease& lease) :
		device(deviceIn), allocator(&allocatorIn), target(targetIn), passId(passIdIn),
		leases(std::move(leasesIn)), generation(lease.generation), image(lease.image) {}

	~VulkanTargetData() {
		framebuffer.reset();
		if (depth.view) {
			device.destroyImageView(depth.view);
		}
		if (depth.image) {
			allocator->DestroyImage(depth.image, depth.allocation);
		}
		attachment.reset();
	}

	VulkanTargetData(const VulkanTargetData&) = delete;
	VulkanTargetData& operator=(const VulkanTargetData&) = delete;
};

// SubPass data
export struct SubPassData {
	PassId parentPass;
	std::vector<vk::AttachmentReference2KHR> attachmentReferences;

	SubPassData() : parentPass(0) {}
	~SubPassData() = default;
};

export template<SchedulerBackend SchedulerType>
class VulkanRasterBackend final : public RasterModule {

public:

	static constexpr std::uint32_t frameCount = 3;

	explicit VulkanRasterBackend(SchedulerType&, std::filesystem::path shaderDirectory = {});
	~VulkanRasterBackend() override;

	VulkanRasterBackend(const VulkanRasterBackend &) = delete;
	VulkanRasterBackend(VulkanRasterBackend &&) noexcept = default;

	VulkanRasterBackend& operator=(const VulkanRasterBackend &) = delete;
	VulkanRasterBackend& operator=(VulkanRasterBackend &&) noexcept = default;

	void Present() override;

	//RenderPass Management
	Entity CreatePass(const ShaderSet&, std::function<void(Entity)>) override;
	Entity CreateSubPass(Entity, const ShaderSet&, std::function<void(Entity)>) override;
	void ExecutePass(Entity, Entity, CommandList&) override;
	void ExecutePassWithFlags(Entity, Entity, CommandList&, PassExecutionFlags) override;
	// Record on the engine graphics queue. The caller synchronizes acquisition,
	// submission, presentation, and retirement of the borrowed image and view.
	Entity CreateTargetPass(const ShaderSet&, std::function<void(Entity)>, vk::Format);
	VulkanTargetId CreateTarget(Entity, const VulkanSuppliedTarget&,
		std::shared_ptr<RenderTargetLeases>, const RenderTargetLease&);
	void RecordTarget(Entity, VulkanTargetId, const RenderTargetLease&,
		const vk::CommandBuffer&, vk::ImageLayout, CommandList&);
	void RemoveTarget(VulkanTargetId);

	//RenderPass Modification
	void CreatePassInput(Entity, Entity, Format) override;
	void CreatePassOutput(Entity, Entity, Format) override;

	Entity CreateSurface(NativeSurfaceHandle, peri::math::Vec2<std::uint32_t>) override;
	void UpdateSurface(Entity, peri::math::Vec2<std::uint32_t>) override;
	void RemoveSurface(Entity) override;
	void AttachSurface(Entity, Entity) override;
	void DetachSurface(Entity, Entity) override;

	// Buffer management
	GPUBufferHandle CreateBuffer(const BufferDesc& desc) override;
	void DestroyBuffer(GPUBufferHandle handle) override;
	GPUDeviceAddress GetBufferGPUAddress(GPUBufferHandle handle) override;
	void UploadBufferData(GPUBufferHandle handle, const void* data, 
		std::size_t size, std::size_t offset = 0) override;
	void* MapBuffer(GPUBufferHandle handle) override;
	void UnmapBuffer(GPUBufferHandle handle) override;
	void FlushBuffer(GPUBufferHandle handle, std::size_t offset = 0, 
		std::size_t size = std::numeric_limits<std::size_t>::max()) override;

	// Bindless allocator (No Graphics API pattern)
	FrameAllocator* GetFrameAllocator() override {
		return frameAllocator_ ? &*frameAllocator_ : nullptr;
	}
	
	void ResetFrameAllocator() override {
		if (frameAllocator_) {
			frameAllocator_->Reset();
		}
	}

	void Compile(CommandList& commandList) override;

	// Material/lighting uniform buffer updates (call before ExecutePass)
	void UpdateMaterial(const void* materialData, std::size_t size);
	void UpdateSceneLighting(const void* lightingData, std::size_t size);

	[[nodiscard]] const VulkanInstance& Instance() const;
	[[nodiscard]] std::uint64_t InstanceHandle() const;
	[[nodiscard]] vk::Device DeviceHandle() const;
	[[nodiscard]] std::uint64_t DeviceIdentity() const;
	[[nodiscard]] vk::PhysicalDevice PhysicalDeviceHandle() const;
	[[nodiscard]] std::uint32_t GraphicsQueueFamily() const;


private:

	SchedulerType& scheduler_;
	std::uint32_t currentFrame_;
	std::filesystem::path shaderDirectory_;
	std::unique_ptr<VulkanInstance> instance_;

	vk::Format ConvertFormat(Format);
	Entity CreatePassForOutput(const ShaderSet&, std::function<void(Entity)>, vk::Format, vk::ImageLayout);

	// ID generators
	SurfaceId nextSurfaceId_ = 1;
	PassId nextPassId_ = 1;
	SubPassId nextSubPassId_ = 1;
	BufferId nextBufferId_ = 1;
	VulkanTargetId nextTargetId_ = 1;

	SurfaceId GenerateSurfaceId() { return nextSurfaceId_++; }
	PassId GeneratePassId() { return nextPassId_++; }
	SubPassId GenerateSubPassId() { return nextSubPassId_++; }
	BufferId GenerateBufferId() { return nextBufferId_++; }

	// Depth buffer management
	void CreateDepthBuffer(DepthBuffer&, peri::math::Vec2<std::uint32_t> size);
	void DestroyDepthBuffer(DepthBuffer&);

	// Command helpers
	void Draw(DrawCommand&, vk::CommandBuffer&);
	void UpdateBuffer(UpdateBufferCommand&, vk::CommandBuffer&);
	void CopyBuffer(CopyBufferCommand&, vk::CommandBuffer&);
	void RecordPass(RenderPassData<SchedulerType>&, VulkanFrameBuffer<SchedulerType>&,
		vk::Extent2D, const vk::CommandBuffer&, CommandList&);
	void FinishPass(SurfaceData<SchedulerType>&, FrameData<SchedulerType>&, const vk::CommandBuffer&, bool);

	// Vulkan infrastructure
	std::vector<VulkanPhysicalDevice> physicalDevices_;
	std::vector<VulkanDevice<SchedulerType>> devices_;
	std::vector<VulkanCommandPool<SchedulerType>> commandPools_;

	// Resource storage (replacing ECS)
	std::unordered_map<SurfaceId, SurfaceData<SchedulerType>> surfaces_;
	std::unordered_map<PassId, RenderPassData<SchedulerType>> renderPasses_;
	std::unordered_map<SubPassId, SubPassData> subPasses_;
	std::unordered_map<BufferId, BufferData> buffers_;
	std::unordered_map<VulkanTargetId, std::unique_ptr<VulkanTargetData<SchedulerType>>> targets_;

	// Staging buffer for uploads (device-local buffers require staging)
	std::optional<BufferData> stagingBuffer_;
	static constexpr std::size_t stagingBufferSize_ = 64 * 1024 * 1024;  // 64 MB staging buffer

	// Bindless infrastructure (No Graphics API pattern with VK_EXT_descriptor_buffer)
	std::optional<VulkanBindlessLayout> bindlessLayout_;
	std::optional<VulkanTextureHeap> textureHeap_;
	std::optional<VulkanSamplerHeap> samplerHeap_;
	std::optional<VulkanGPUAllocator> gpuAllocator_;
	std::optional<VulkanFrameAllocator> frameAllocator_;

public:
	// Expose GPU allocator for bindless patterns
	[[nodiscard]] VulkanGPUAllocator* GPUAllocator() { 
		return gpuAllocator_ ? &*gpuAllocator_ : nullptr; 
	}
};

// Template implementations
template<SchedulerBackend SchedulerType>
VulkanRasterBackend<SchedulerType>::VulkanRasterBackend(
	SchedulerType& scheduler, std::filesystem::path shaderDirectory):
	scheduler_(scheduler),
	currentFrame_(0),
	shaderDirectory_(shaderDirectory.empty() ? std::filesystem::path(SOUL_SHADER_DIR) : std::move(shaderDirectory))
{
	// setup Vulkan app info
	vk::ApplicationInfo appInfo;
	appInfo.apiVersion = vk::ApiVersion14;  // Vulkan 1.4
	appInfo.applicationVersion =
		vk::makeApiVersion(0, 1, 0, 0);  // TODO forward the application version here
	appInfo.pApplicationName = "Soul Engine";  // TODO forward the application name here
	appInfo.engineVersion = vk::makeApiVersion(0, 1, 0, 0);  // TODO forward the engine version here
	appInfo.pEngineName = "Soul Engine";  // TODO forward the engine name here


	std::vector<std::string> validationLayers;
	std::vector<std::string> instanceExtensions {
		"VK_KHR_surface",
		"VK_KHR_get_surface_capabilities2"};

	// Platform-specific surface extension
#ifdef _WIN32
	instanceExtensions.push_back("VK_KHR_win32_surface");
#elif defined(__linux__)
	instanceExtensions.push_back("VK_KHR_xcb_surface");
	instanceExtensions.push_back("VK_KHR_xlib_surface");
	instanceExtensions.push_back("VK_KHR_wayland_surface");
#elif defined(__APPLE__)
	instanceExtensions.push_back("VK_EXT_metal_surface");
	instanceExtensions.push_back("VK_KHR_portability_enumeration");
#endif

	if constexpr (Compiler::Debug()) {
		validationLayers.push_back("VK_LAYER_KHRONOS_validation");
		instanceExtensions.push_back("VK_EXT_debug_utils");
		instanceExtensions.push_back("VK_EXT_validation_features");  // For GPU-AV
	}

	instance_.reset(new VulkanInstance(appInfo, validationLayers, instanceExtensions));

	std::vector<std::string> deviceExtensions {
		"VK_KHR_swapchain",
		"VK_EXT_descriptor_buffer",       // Required for bindless texture heap
		"VK_EXT_extended_dynamic_state3", // Required for dynamic blend state
		"VK_EXT_mesh_shader",             // Required for mesh/task shaders
	};
	// Note: Many extensions promoted to core in Vulkan 1.4
	// - VK_KHR_buffer_device_address (core in 1.2)
	// - VK_KHR_synchronization2 (core in 1.3)
	// - VK_KHR_dynamic_rendering (core in 1.3)

	// TODO: Device groups and multiple devices
	physicalDevices_ = instance_->EnumeratePhysicalDevices();
	devices_.push_back(VulkanDevice(scheduler_, instance_->Handle(), physicalDevices_[0].Handle(),
		validationLayers, deviceExtensions, vk::ApiVersion14));

	// TODO: One pool per device per render image set
	commandPools_.reserve(devices_.size());

	for (auto& vkDevice : devices_) {
		commandPools_.push_back(VulkanCommandPool(scheduler_, vkDevice));
	}

	// Initialize bindless infrastructure
	auto& device = devices_[0].Logical();
	auto& physicalDevice = devices_[0].Physical();
	auto& allocator = devices_[0].Allocator();
	
	// Create the global bindless layout (pipeline layout + descriptor set layout)
	bindlessLayout_.emplace(device);
	
	// Create texture and sampler heaps using VK_EXT_descriptor_buffer
	textureHeap_.emplace(device, physicalDevice, allocator, VulkanBindlessLayout::MaxTextureCount);
	samplerHeap_.emplace(device, physicalDevice, allocator, VulkanBindlessLayout::MaxSamplerCount);
	
	// Create GPU allocator for bindless root arguments
	gpuAllocator_.emplace(device, physicalDevice, allocator);
	
	// Create frame allocator for per-frame bindless data
	frameAllocator_.emplace(device, allocator);
}

template<SchedulerBackend SchedulerType>
VulkanRasterBackend<SchedulerType>::~VulkanRasterBackend()
{
	// Wait for all GPU work to complete before destroying resources
	if (!devices_.empty()) {
		devices_[0].Logical().waitIdle();
		for (auto& [id, surface] : surfaces_) {
			surface.swapchainFramebuffers.clear();
			DestroyDepthBuffer(surface.depthBuffer);
		}
		auto& allocator = devices_[0].Allocator();
		for (auto& [id, buffer] : buffers_) {
			if (buffer.buffer) {
				allocator.DestroyBuffer(buffer.buffer, buffer.allocation);
			}
		}
		if (stagingBuffer_ && stagingBuffer_->buffer) {
			allocator.DestroyBuffer(stagingBuffer_->buffer, stagingBuffer_->allocation);
		}
	}
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::Present()
{
	if (surfaces_.empty()) {
		return;
	}

	// Present all surfaces that have valid swapchains
	for (auto& vkDevice : devices_) {
		std::vector<vk::Semaphore> presentSemaphores;
		std::vector<vk::SwapchainKHR> presentSwapChains;
		std::vector<std::uint32_t> imageIndices;
		std::vector<SurfaceId> presentedSurfaces;

		for (auto& [surfaceId, surfaceData] : surfaces_) {
			if (!surfaceData.swapChain.has_value()) {
				continue;
			}

			auto& swapChain = surfaceData.swapChain.value();
			if (swapChain.Device() != vkDevice.Logical()) {
				continue;
			}

			// Get the render finished semaphore for this frame
			if (currentFrame_ < surfaceData.frames.size()) {
				auto& frameData = surfaceData.frames[currentFrame_];
				if (frameData.readyToPresent && frameData.renderFinishedSemaphore.has_value()) {
					presentSemaphores.push_back(frameData.renderFinishedSemaphore->Handle());
					imageIndices.push_back(swapChain.ActiveImageIndex());
					presentSwapChains.push_back(swapChain.Handle());
					presentedSurfaces.push_back(surfaceId);
					frameData.readyToPresent = false;  // Reset for next frame
				}
			}
		}

		if (!presentSwapChains.empty()) {
			auto graphicsQueues = vkDevice.GraphicsQueues();
			if (!graphicsQueues.empty()) {
				auto presentResult = graphicsQueues[0].Present(presentSemaphores, presentSwapChains, imageIndices);

				// Handle swapchain out of date - will be recreated on next frame
				if (presentResult == vk::Result::eErrorOutOfDateKHR ||
					presentResult == vk::Result::eSuboptimalKHR) {
					for (auto surfaceId : presentedSurfaces) {
						surfaces_.at(surfaceId).needsSwapchainRecreation = true;
					}
				} else if (presentResult != vk::Result::eSuccess) {
					throw std::runtime_error("Vulkan swapchain presentation failed");
				}
			}
		}
	}

	// Advance to next frame
	currentFrame_ = (currentFrame_ + 1) % frameCount;
}

// NOTE: Legacy descriptor infrastructure removed in favor of bindless pattern.
// Material/lighting data is now passed via GPU pointers in root constants.
// See: DrawWithPointersCommand, VulkanBindlessLayout, VulkanGPUAllocator

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::UpdateMaterial([[maybe_unused]] const void* materialData, [[maybe_unused]] std::size_t size)
{
	// TODO: With bindless, material data should be allocated via GPUAllocator
	// and passed as a GPU pointer in the draw command's vertexData/pixelData.
	// This legacy function is kept as a stub for now.
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::UpdateSceneLighting([[maybe_unused]] const void* lightingData, [[maybe_unused]] std::size_t size)
{
	// TODO: With bindless, lighting data should be allocated via GPUAllocator
	// and passed as a GPU pointer in the draw command's pixelData.
	// This legacy function is kept as a stub for now.
}

template<SchedulerBackend SchedulerType>
Entity VulkanRasterBackend<SchedulerType>::CreatePass(const ShaderSet& shaderSet, std::function<void(Entity)> function)
{
	return CreatePassForOutput(shaderSet, std::move(function), vk::Format::eB8G8R8A8Unorm,
		vk::ImageLayout::ePresentSrcKHR);
}

template<SchedulerBackend SchedulerType>
Entity VulkanRasterBackend<SchedulerType>::CreateTargetPass(
	const ShaderSet& shaderSet, std::function<void(Entity)> function, vk::Format format)
{
	if (format != vk::Format::eR8G8B8A8Unorm && format != vk::Format::eR8G8B8A8Srgb) {
		throw std::invalid_argument("Unsupported Vulkan target format");
	}
	return CreatePassForOutput(shaderSet, std::move(function), format, vk::ImageLayout::eShaderReadOnlyOptimal);
}

template<SchedulerBackend SchedulerType>
VulkanTargetId VulkanRasterBackend<SchedulerType>::CreateTarget(
	Entity passEntity, const VulkanSuppliedTarget& target,
	std::shared_ptr<RenderTargetLeases> leases, const RenderTargetLease& lease)
{
	PassId passId;
	std::memcpy(&passId, &passEntity, sizeof(passId));
	auto pass = renderPasses_.find(passId);
	if (pass == renderPasses_.end() || !pass->second.renderPass ||
		pass->second.attachments[0].format != target.format ||
		pass->second.attachments[0].finalLayout != vk::ImageLayout::eShaderReadOnlyOptimal) {
		throw std::invalid_argument("Render pass is incompatible with the supplied target");
	}
	if (target.device != devices_[0].Logical() || !target.image || !target.view ||
		target.extent.width == 0 || target.extent.height == 0) {
		throw std::invalid_argument("Invalid Vulkan target or logical device");
	}
	if (!leases) {
		throw std::invalid_argument("Missing render target lease tracker");
	}
	const auto description = leases->AcquiredDescription(lease);
	const auto expectedFormat = target.format == vk::Format::eR8G8B8A8Srgb ?
		Format::RGBA8_SRGB : Format::RGBA8_UNORM;
	if (description.width != target.extent.width || description.height != target.extent.height ||
		description.samples != 1 || description.device != DeviceIdentity() || description.format != expectedFormat) {
		throw std::invalid_argument("Lease description does not match the Vulkan target");
	}
	if (nextTargetId_ == 0) {
		throw std::overflow_error("Vulkan target identifiers exhausted");
	}

	auto data = std::make_unique<VulkanTargetData<SchedulerType>>(
		devices_[0].Logical(), devices_[0].Allocator(), target, passId, std::move(leases), lease);
	CreateDepthBuffer(data->depth, {target.extent.width, target.extent.height});
	if (!data->depth.IsValid()) {
		throw std::runtime_error("Failed to allocate target depth attachment");
	}
	std::array<vk::ImageView, 2> views{target.view, data->depth.view};
	auto extent = target.extent;
	data->framebuffer.emplace(devices_[0].Logical(), views, *pass->second.renderPass, extent);
	data->attachment.emplace(data->leases->AttachImage(lease));
	const auto id = nextTargetId_;
	targets_.emplace(id, std::move(data));
	++nextTargetId_;
	return id;
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::RecordTarget(
	Entity passEntity, VulkanTargetId targetId, const RenderTargetLease& lease, const vk::CommandBuffer& commands,
	vk::ImageLayout previousLayout, CommandList& commandList)
{
	PassId passId;
	std::memcpy(&passId, &passEntity, sizeof(passId));
	auto pass = renderPasses_.find(passId);
	auto target = targets_.find(targetId);
	if (pass == renderPasses_.end() || target == targets_.end() ||
		target->second->passId != passId || !commands) {
		throw std::invalid_argument("Invalid pass, target, or command buffer");
	}
	if (lease.generation != target->second->generation || lease.image != target->second->image) {
		throw std::invalid_argument("Lease does not identify this Vulkan target");
	}
	(void)target->second->leases->AcquiredDescription(lease);
	if (previousLayout != vk::ImageLayout::eUndefined &&
		previousLayout != vk::ImageLayout::eShaderReadOnlyOptimal &&
		previousLayout != vk::ImageLayout::eTransferSrcOptimal) {
		throw std::invalid_argument("Unsupported previous Vulkan target layout");
	}

	vk::ImageMemoryBarrier2 barrier;
	barrier.srcStageMask = previousLayout == vk::ImageLayout::eUndefined ?
		vk::PipelineStageFlagBits2::eNone : vk::PipelineStageFlagBits2::eAllCommands;
	barrier.srcAccessMask = previousLayout == vk::ImageLayout::eUndefined ?
		vk::AccessFlags2{} : vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite;
	barrier.dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
	barrier.dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite;
	barrier.oldLayout = previousLayout;
	barrier.newLayout = vk::ImageLayout::eColorAttachmentOptimal;
	barrier.srcQueueFamilyIndex = std::numeric_limits<std::uint32_t>::max();
	barrier.dstQueueFamilyIndex = std::numeric_limits<std::uint32_t>::max();
	barrier.image = target->second->target.image;
	barrier.subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
	vk::DependencyInfo dependency;
	dependency.imageMemoryBarrierCount = 1;
	dependency.pImageMemoryBarriers = &barrier;
	commands.pipelineBarrier2(dependency);

	RecordPass(pass->second, *target->second->framebuffer,
		target->second->target.extent, commands, commandList);

	barrier.srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
	barrier.srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite;
	barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
	barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
	barrier.oldLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
	barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
	commands.pipelineBarrier2(dependency);
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::RemoveTarget(VulkanTargetId targetId)
{
	auto target = targets_.find(targetId);
	if (target == targets_.end()) {
		throw std::invalid_argument("Unknown Vulkan target");
	}
	devices_[0].Synchronize();
	target->second->leases->BeginDetachImage(target->second->generation, target->second->image);
	targets_.erase(target);
}

template<SchedulerBackend SchedulerType>
Entity VulkanRasterBackend<SchedulerType>::CreatePassForOutput(
	[[maybe_unused]] const ShaderSet& shaderSet, std::function<void(Entity)> function,
	vk::Format format, vk::ImageLayout finalLayout)
{
	// Generate new pass ID
	const PassId passId = GeneratePassId();

	// Create pass data storage
	auto [passIterator, inserted] = renderPasses_.try_emplace(passId);
	auto& passData = passIterator->second;

	// === Color attachment (index 0) ===
	const std::uint32_t colorAttachmentIndex = static_cast<std::uint32_t>(passData.attachments.size());

	vk::AttachmentDescription2KHR& colorAttachment = passData.attachments.emplace_back();
	colorAttachment.sType = vk::StructureType::eAttachmentDescription2;
	colorAttachment.pNext = nullptr;
	colorAttachment.flags = vk::AttachmentDescriptionFlags();
	colorAttachment.format = format;
	colorAttachment.samples = vk::SampleCountFlagBits::e1;
	colorAttachment.loadOp = vk::AttachmentLoadOp::eClear;
	colorAttachment.storeOp = vk::AttachmentStoreOp::eStore;
	colorAttachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
	colorAttachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
	colorAttachment.initialLayout = finalLayout == vk::ImageLayout::ePresentSrcKHR ?
		vk::ImageLayout::eUndefined : vk::ImageLayout::eColorAttachmentOptimal;
	colorAttachment.finalLayout = finalLayout;

	// === Depth attachment (index 1) ===
	const std::uint32_t depthAttachmentIndex = static_cast<std::uint32_t>(passData.attachments.size());

	vk::AttachmentDescription2KHR& depthAttachment = passData.attachments.emplace_back();
	depthAttachment.sType = vk::StructureType::eAttachmentDescription2;
	depthAttachment.pNext = nullptr;
	depthAttachment.flags = vk::AttachmentDescriptionFlags();
	depthAttachment.format = vk::Format::eD32Sfloat;  // D32 for best precision
	depthAttachment.samples = vk::SampleCountFlagBits::e1;
	depthAttachment.loadOp = vk::AttachmentLoadOp::eClear;
	depthAttachment.storeOp = vk::AttachmentStoreOp::eDontCare;  // Don't need to store depth
	depthAttachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
	depthAttachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
	depthAttachment.initialLayout = vk::ImageLayout::eUndefined;
	depthAttachment.finalLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

	// Create color attachment reference for subpass
	vk::AttachmentReference2KHR colorAttachmentRef;
	colorAttachmentRef.sType = vk::StructureType::eAttachmentReference2;
	colorAttachmentRef.pNext = nullptr;
	colorAttachmentRef.attachment = colorAttachmentIndex;
	colorAttachmentRef.layout = vk::ImageLayout::eColorAttachmentOptimal;
	colorAttachmentRef.aspectMask = vk::ImageAspectFlagBits::eColor;

	// Create depth attachment reference for subpass
	vk::AttachmentReference2KHR depthAttachmentRef;
	depthAttachmentRef.sType = vk::StructureType::eAttachmentReference2;
	depthAttachmentRef.pNext = nullptr;
	depthAttachmentRef.attachment = depthAttachmentIndex;
	depthAttachmentRef.layout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
	depthAttachmentRef.aspectMask = vk::ImageAspectFlagBits::eDepth;

	// Create default subpass
	const SubPassId subPassId = GenerateSubPassId();
	auto [subPassIterator, subPassInserted] = subPasses_.try_emplace(subPassId);
	auto& subPassData = subPassIterator->second;
	subPassData.parentPass = passId;
	subPassData.attachmentReferences.push_back(colorAttachmentRef);

	// Call user function with subpass entity (using subPassId as Entity value)
	Entity subPassEntity;
	std::memcpy(&subPassEntity, &subPassId, sizeof(SubPassId));
	function(subPassEntity);

	// Create the VulkanSubPass object with depth attachment
	passData.subPasses.emplace_back(subPassData.attachmentReferences, depthAttachmentRef);

	// Build subpass descriptions
	std::vector<vk::SubpassDescription2KHR> subPassDescriptions;
	for (const auto& subPass : passData.subPasses) {
		subPassDescriptions.push_back(subPass.Description());
	}

	{
		vk::SubpassDependency2 acquire;
		acquire.srcSubpass = vk::SubpassExternal;
		acquire.dstSubpass = 0;
		acquire.srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput |
			vk::PipelineStageFlagBits::eEarlyFragmentTests | vk::PipelineStageFlagBits::eLateFragmentTests;
		acquire.dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput |
			vk::PipelineStageFlagBits::eEarlyFragmentTests | vk::PipelineStageFlagBits::eLateFragmentTests;
		acquire.srcAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentWrite;
		acquire.dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite |
			vk::AccessFlagBits::eDepthStencilAttachmentRead | vk::AccessFlagBits::eDepthStencilAttachmentWrite;
		passData.dependencies.push_back(acquire);
	}
	if (finalLayout == vk::ImageLayout::ePresentSrcKHR) {
		vk::SubpassDependency2 present;
		present.srcSubpass = 0;
		present.dstSubpass = vk::SubpassExternal;
		present.srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput;
		present.dstStageMask = vk::PipelineStageFlagBits::eBottomOfPipe;
		present.srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite;
		passData.dependencies.push_back(present);
	}

	// Create the VulkanRenderPass
	passData.renderPass.emplace(devices_[0], passData.attachments, subPassDescriptions, passData.dependencies);

	// Load shaders and create pipeline using the global bindless layout
	// Shader naming convention: <name>.<stage>.spv
	const auto& shaderDir = shaderDirectory_;
	
	// PBR shaders for mesh rendering (primary)
	std::filesystem::path pbrVertexPath = shaderDir / "pbr.vertex.spv";
	std::filesystem::path pbrFragmentPath = shaderDir / "pbr.fragment.spv";
	
	// Triangle shaders (fallback for testing)
	std::filesystem::path triangleVertexPath = shaderDir / "triangle.vertex.spv";
	std::filesystem::path triangleFragmentPath = shaderDir / "triangle.fragment.spv";
	
	// Mesh shader paths (preferred for 3D geometry)
	std::filesystem::path pbrMeshPath = shaderDir / "pbr_mesh.mesh.spv";
	std::filesystem::path pbrMeshFragmentPath = shaderDir / "pbr_mesh.fragment.spv";
	std::filesystem::path pbrTaskPath = shaderDir / "pbr_task.amplification.spv";
	std::filesystem::path pbrTaskMeshPath = shaderDir / "pbr_task.mesh.spv";

	// Use the global bindless pipeline layout for all pipelines
	vk::PipelineLayout bindlessPipelineLayout = bindlessLayout_->Handle();

	// Prefer mesh shaders for modern GPU-driven rendering with meshlets
	// DrawWithPointers will automatically dispatch drawMeshTasksEXT for mesh pipelines
	// DrawMeshTasks gives explicit control over workgroup dispatch
	if (std::filesystem::exists(pbrMeshPath) && std::filesystem::exists(pbrMeshFragmentPath)) {
		// Mesh shader PBR pipeline (works with MeshShaderData containing meshlets)
		std::vector<VulkanShader> shaders;
		shaders.emplace_back(devices_[0].Logical(), vk::ShaderStageFlagBits::eMeshEXT,
			pbrMeshPath, "main");
		shaders.emplace_back(devices_[0].Logical(), vk::ShaderStageFlagBits::eFragment,
			pbrMeshFragmentPath, "main");

		// Mesh shader config: no vertex input, depth enabled
		VulkanPipelineConfig pipelineConfig = VulkanPipelineConfig::MeshShaderBindless();
		pipelineConfig.cullMode = vk::CullModeFlagBits::eBack;

		passData.pipelines.emplace_back(
			devices_[0].Logical(),
			shaders,
			passData.renderPass->Handle(),
			0,  // subpass index
			pipelineConfig,
			bindlessPipelineLayout);
	}
	else if (std::filesystem::exists(pbrVertexPath) && std::filesystem::exists(pbrFragmentPath)) {
		// Fallback: Vertex shader PBR pipeline (works with VertexShaderData)
		std::vector<VulkanShader> shaders;
		shaders.emplace_back(devices_[0].Logical(), vk::ShaderStageFlagBits::eVertex,
			pbrVertexPath, "main");
		shaders.emplace_back(devices_[0].Logical(), vk::ShaderStageFlagBits::eFragment,
			pbrFragmentPath, "main");

		// Bindless pattern: no vertex input (data via GPU pointers), depth enabled
		VulkanPipelineConfig pipelineConfig;
		pipelineConfig.vertexFormat = VertexFormat::None;
		pipelineConfig.depthTest = true;
		pipelineConfig.depthWrite = true;
		pipelineConfig.cullMode = vk::CullModeFlagBits::eBack;

		passData.pipelines.emplace_back(
			devices_[0].Logical(),
			shaders,
			passData.renderPass->Handle(),
			0,  // subpass index
			pipelineConfig,
			bindlessPipelineLayout);  // Use global bindless layout
	}
	else if (std::filesystem::exists(triangleVertexPath) && std::filesystem::exists(triangleFragmentPath)) {
		// Fallback: simple triangle pipeline with bindless layout
		std::vector<VulkanShader> shaders;
		shaders.emplace_back(devices_[0].Logical(), vk::ShaderStageFlagBits::eVertex,
			triangleVertexPath, "main");
		shaders.emplace_back(devices_[0].Logical(), vk::ShaderStageFlagBits::eFragment,
			triangleFragmentPath, "main");

		// Simple pipeline: no vertex input, no depth
		VulkanPipelineConfig pipelineConfig;
		pipelineConfig.vertexFormat = VertexFormat::None;
		pipelineConfig.depthTest = false;
		pipelineConfig.depthWrite = false;
		pipelineConfig.cullMode = vk::CullModeFlagBits::eNone;

		passData.pipelines.emplace_back(
			devices_[0].Logical(),
			shaders,
			passData.renderPass->Handle(),
			0,  // subpass index
			pipelineConfig,
			bindlessPipelineLayout);  // Use global bindless layout
	}

	if (passData.pipelines.empty()) {
		renderPasses_.erase(passId);
		subPasses_.erase(subPassId);
		throw std::runtime_error("No shader pipeline is available for the Vulkan render pass");
	}

	// Return pass ID as Entity
	Entity passEntity;
	std::memcpy(&passEntity, &passId, sizeof(PassId));
	return passEntity;
}

template<SchedulerBackend SchedulerType>
Entity VulkanRasterBackend<SchedulerType>::CreateSubPass(Entity renderPassEntity,
	[[maybe_unused]] const ShaderSet& shaderSet,
	std::function<void(Entity)> function)
{
	// Extract pass ID from Entity
	PassId passId;
	std::memcpy(&passId, &renderPassEntity, sizeof(PassId));

	auto passIt = renderPasses_.find(passId);
	if (passIt == renderPasses_.end()) {
		return Entity(); // Invalid pass
	}

	// Create new subpass
	const SubPassId subPassId = GenerateSubPassId();
	auto [subPassIterator, inserted] = subPasses_.try_emplace(subPassId);
	auto& subPassData = subPassIterator->second;
	subPassData.parentPass = passId;

	// Call user function
	Entity subPassEntity;
	std::memcpy(&subPassEntity, &subPassId, sizeof(SubPassId));
	function(subPassEntity);

	// Add subpass to parent pass
	passIt->second.subPasses.emplace_back(subPassData.attachmentReferences);

	return subPassEntity;
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::ExecutePass(Entity renderPassEntity,
	Entity surfaceEntity,
	CommandList& commandList)
{
	// Legacy single-pass execution - wraps ExecutePassWithFlags
	ExecutePassWithFlags(renderPassEntity, surfaceEntity, commandList, PassExecutionFlags::SinglePass);
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::ExecutePassWithFlags(Entity renderPassEntity,
	Entity surfaceEntity,
	CommandList& commandList,
	PassExecutionFlags flags)
{
	const bool isFirstPass = HasFlag(flags, PassExecutionFlags::FirstPass);
	const bool isLastPass = HasFlag(flags, PassExecutionFlags::LastPass);

	// Extract IDs from Entities
	PassId passId;
	std::memcpy(&passId, &renderPassEntity, sizeof(PassId));

	SurfaceId surfaceId;
	std::memcpy(&surfaceId, &surfaceEntity, sizeof(SurfaceId));

	// Find pass and surface data
	auto passIt = renderPasses_.find(passId);
	auto surfaceIt = surfaces_.find(surfaceId);

	if (passIt == renderPasses_.end() || surfaceIt == surfaces_.end()) {
		return; // Invalid pass or surface
	}

	auto& passData = passIt->second;
	auto& surfaceData = surfaceIt->second;

	if (!passData.renderPass.has_value()) {
		return; // Pass not fully initialized
	}

	if (!surfaceData.swapChain.has_value() && !surfaceData.needsSwapchainRecreation) {
		return; // No swapchain
	}

	auto& renderPass = passData.renderPass.value();

	// Check frame data
	if (currentFrame_ >= surfaceData.frames.size()) {
		return;
	}

	auto& frameData = surfaceData.frames[currentFrame_];
	if (!frameData.imageAvailableSemaphore.has_value() ||
		!frameData.renderFinishedSemaphore.has_value() ||
		!frameData.frameTimeline.has_value() ||
		!frameData.commandBuffer.has_value()) {
		return;
	}

	// Get the per-frame command buffer
	auto& commandBuffer = frameData.commandBuffer.value();
	auto& commandBufferHandle = commandBuffer.Handle();

	// =====================================================================
	// FIRST PASS ONLY: Swapchain management, timeline wait, acquire, begin command buffer
	// =====================================================================
	if (isFirstPass) {
		// Check if swapchain needs recreation
		if (surfaceData.needsSwapchainRecreation) {
			if (surfaceData.size.x == 0 || surfaceData.size.y == 0) {
				surfaceData.frameAcquired = false;
				return;
			}
			// Wait for device idle before recreating swapchain
			devices_[0].Synchronize();

			// Update surface format
			surfaceData.surface.UpdateFormat(devices_[0]);

			// Check if surface has valid extent (not minimized)
			const auto& physicalDevice = devices_[0].Physical();
			vk::SurfaceCapabilitiesKHR surfaceCaps =
				physicalDevice.getSurfaceCapabilitiesKHR(surfaceData.surface.Handle());

			if (surfaceCaps.currentExtent.width == 0 || surfaceCaps.currentExtent.height == 0) {
				// Window is minimized or has no extent, skip this frame
				surfaceData.frameAcquired = false;
				return;
			}

			// Recreate swapchain
			VulkanSwapChain<SchedulerType>* oldSwapChain =
				surfaceData.swapChain.has_value() ? &surfaceData.swapChain.value() : nullptr;

			auto newSwapChainResult = VulkanSwapChain<SchedulerType>::Create(
				devices_[0], surfaceData.surface, false,
				{surfaceData.size.x, surfaceData.size.y}, oldSwapChain);

			if (newSwapChainResult.has_value()) {
				surfaceData.swapchainFramebuffers.clear();
				DestroyDepthBuffer(surfaceData.depthBuffer);
				surfaceData.swapChain.emplace(std::move(newSwapChainResult.value()));

				// Recreate framebuffers with new swapchain image views
				auto& newSwapChain = surfaceData.swapChain.value();
				auto imageViews = newSwapChain.ImageViews();
				auto swapChainSize = newSwapChain.Size();

				// Recreate depth buffer to match new swapchain size
				CreateDepthBuffer(surfaceData.depthBuffer, {swapChainSize.width, swapChainSize.height});

				// Clear old framebuffers and create new ones for each swapchain image
				for (std::size_t i = 0; i < imageViews.size(); ++i) {
					std::vector<vk::ImageView> attachments = {imageViews[i]};
					// Add depth attachment if available
					if (surfaceData.depthBuffer.IsValid()) {
						attachments.push_back(surfaceData.depthBuffer.view);
					}
					surfaceData.swapchainFramebuffers.emplace_back(
						devices_[0].Logical(),
						attachments,
						renderPass,
						swapChainSize);
				}

				surfaceData.needsSwapchainRecreation = false;
			} else {
				surfaceData.frameAcquired = false;
				return; // Recreation failed, try again next frame
			}
		}

		// Get swapchain reference AFTER potential recreation
		auto& swapChain = surfaceData.swapChain.value();

		// Wait for this frame's previous GPU work to complete using timeline semaphore
		// This ensures command buffer and binary semaphore from previous use are free
		if (frameData.timelineValue > 0) {
			frameData.frameTimeline->Wait(frameData.timelineValue);
		}

		// Acquire next swapchain image
		auto acquireResult = swapChain.AcquireImage(frameData.imageAvailableSemaphore->Handle());
		if (!acquireResult.has_value()) {
			// Mark for recreation - the device sync in recreation will handle semaphore cleanup
			surfaceData.needsSwapchainRecreation = true;
			surfaceData.frameAcquired = false;
			return;
		}

		// Store acquired image index for use by all passes this frame
		surfaceData.currentAcquiredImageIndex = acquireResult.value();
		surfaceData.frameAcquired = true;

		// Increment timeline value for this frame's submission
		frameData.timelineValue++;

		// Reset command buffer explicitly before beginning
		// This is required when reusing command buffers - the implicit reset in begin()
		// can fail if the validation layer's state tracking is inconsistent
		commandBufferHandle.reset(vk::CommandBufferResetFlags{});

		// Begin command buffer
		vk::CommandBufferBeginInfo beginInfo;
		beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
		commandBufferHandle.begin(beginInfo);
	}

	// =====================================================================
	// ALL PASSES: Check if frame was acquired, record render pass commands
	// =====================================================================
	if (!surfaceData.frameAcquired) {
		return; // Frame not acquired, skip rendering
	}

	// Get the acquired image index for framebuffer selection
	auto acquiredImageIndex = surfaceData.currentAcquiredImageIndex;
	if (acquiredImageIndex >= surfaceData.swapchainFramebuffers.size()) {
		// Framebuffers not ready yet
		return;
	}
	auto& framebuffer = surfaceData.swapchainFramebuffers[acquiredImageIndex];
	auto& swapChain = surfaceData.swapChain.value();
	auto swapChainSize = swapChain.Size();

	RecordPass(passData, framebuffer, swapChainSize, commandBufferHandle, commandList);
	FinishPass(surfaceData, frameData, commandBufferHandle, isLastPass);
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::RecordPass(
	RenderPassData<SchedulerType>& passData,
	VulkanFrameBuffer<SchedulerType>& framebuffer,
	vk::Extent2D swapChainSize,
	const vk::CommandBuffer& commandBufferHandle,
	CommandList& commandList)
{
	auto& renderPass = passData.renderPass.value();

	// Set up render pass begin info with color and depth clear values
	std::array<vk::ClearValue, 2> clearValues;
	clearValues[0].color = vk::ClearColorValue(std::array<float, 4> {0.0f, 0.0f, 0.2f, 1.0f});
	clearValues[1].depthStencil = vk::ClearDepthStencilValue(1.0f, 0);  // Clear depth to 1.0 (far plane)

	vk::RenderPassBeginInfo renderPassBeginInfo;
	renderPassBeginInfo.renderPass = renderPass.Handle();
	renderPassBeginInfo.framebuffer = framebuffer.Handle();
	renderPassBeginInfo.renderArea.offset = vk::Offset2D{0, 0};
	renderPassBeginInfo.renderArea.extent = swapChainSize;
	renderPassBeginInfo.clearValueCount = static_cast<std::uint32_t>(clearValues.size());
	renderPassBeginInfo.pClearValues = clearValues.data();

	// Begin render pass
	commandBufferHandle.beginRenderPass(renderPassBeginInfo, vk::SubpassContents::eInline);

	// Set viewport and scissor
	// Use negative height to flip Y-axis (Vulkan has Y-down, OpenGL/GLM has Y-up)
	vk::Viewport viewport;
	viewport.x = 0.0f;
	viewport.y = static_cast<float>(swapChainSize.height);  // Start at bottom
	viewport.width = static_cast<float>(swapChainSize.width);
	viewport.height = -static_cast<float>(swapChainSize.height);  // Negative to flip Y
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;
	commandBufferHandle.setViewport(0, viewport);

	vk::Rect2D scissor;
	scissor.offset = vk::Offset2D{0, 0};
	scissor.extent = swapChainSize;
	commandBufferHandle.setScissor(0, scissor);

	// Bind pipeline if available
	if (!passData.pipelines.empty()) {
		const auto& boundPipeline = passData.pipelines[0];
		const bool isMeshPipeline = boundPipeline.IsMeshPipeline();
		
		commandBufferHandle.bindPipeline(vk::PipelineBindPoint::eGraphics, boundPipeline.Handle());

		// Bind descriptor buffers (VK_EXT_descriptor_buffer)
		// Two buffers: sampler heap (binding 0) and texture heap (binding 1)
		std::array<vk::DescriptorBufferBindingInfoEXT, 2> bufferBindings;
		
		// Sampler descriptor buffer
		bufferBindings[0].address = samplerHeap_->GPUAddress();
		bufferBindings[0].usage = vk::BufferUsageFlagBits::eSamplerDescriptorBufferEXT;
		
		// Texture (resource) descriptor buffer  
		bufferBindings[1].address = textureHeap_->GPUAddress();
		bufferBindings[1].usage = vk::BufferUsageFlagBits::eResourceDescriptorBufferEXT;
		
		// Bind descriptor buffers (VK_EXT_descriptor_buffer via dynamic dispatch)
		commandBufferHandle.bindDescriptorBuffersEXT(bufferBindings);
		
		// Set descriptor buffer offsets for set 0
		// Buffer indices: 0 = sampler buffer, 1 = texture buffer
		// Both start at offset 0 in their respective buffers
		vk::PipelineLayout pipelineLayout = boundPipeline.LayoutHandle();
		std::array<std::uint32_t, 2> bufferIndices = {0, 1};  // sampler at index 0, texture at index 1
		std::array<vk::DeviceSize, 2> offsets = {0, 0};
		
		commandBufferHandle.setDescriptorBufferOffsetsEXT(
			vk::PipelineBindPoint::eGraphics,
			pipelineLayout,
			0,  // firstSet
			bufferIndices,
			offsets
		);

		// Process command list commands using the bindless pattern
		bool hasDrawCommands = false;
		for (std::size_t i = 0; i < commandList.CommandCount(); ++i) {
			switch (commandList.GetCommandType(i)) {
				case CommandType::DrawIndexed: {
					const auto& cmd = commandList.GetDrawIndexed(i);
					commandBufferHandle.drawIndexed(cmd.indexCount, cmd.instanceCount, 
						cmd.firstIndex, cmd.vertexOffset, cmd.firstInstance);
					hasDrawCommands = true;
					break;
				}
				case CommandType::Draw: {
					const auto& cmd = commandList.GetDraw(i);
					commandBufferHandle.draw(cmd.vertexCount, cmd.instanceCount, 
						cmd.firstVertex, cmd.firstInstance);
					hasDrawCommands = true;
					break;
				}
				case CommandType::DrawWithPointers: {
					// Push RootConstants with GPU pointers then draw
					const auto& cmd = commandList.GetDrawWithPointers(i);
					
					// Push the root constants (GPU pointers)
					VulkanBindlessLayout::RootConstants rootConstants;
					rootConstants.vertexData = cmd.vertexData;
					rootConstants.pixelData = cmd.pixelData;
					
					// Stage flags must match the pipeline layout declaration exactly
					// Include ALL stages from the layout to satisfy Vulkan spec
					commandBufferHandle.pushConstants(
						pipelineLayout,
						vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment | 
						vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eMeshEXT | 
						vk::ShaderStageFlagBits::eTaskEXT,
						0,
						sizeof(VulkanBindlessLayout::RootConstants),
						&rootConstants
					);
					
					// Use appropriate draw call based on pipeline type
					if (isMeshPipeline) {
						// Mesh shader pipeline: dispatch meshlet workgroups
						// For DrawWithPointers, we need to calculate workgroup count from meshlet count
						// The meshData should contain meshlet count in its structure
						// For now, dispatch 1 workgroup - caller should use DrawMeshTasks for proper control
						// TODO: Read meshlet count from meshData structure
						std::uint32_t meshletCount = cmd.IsIndexed() ? 
							(cmd.indexCount / 3 / 124 + 1) : // Estimate: triangles / max_prims_per_meshlet
							1;
						commandBufferHandle.drawMeshTasksEXT(meshletCount, 1, 1);
					} else {
						// Vertex shader pipeline: standard draw
						std::uint32_t vertexCount = cmd.IsIndexed() ? cmd.indexCount : cmd.vertexCount;
						commandBufferHandle.draw(vertexCount, cmd.instanceCount,
							cmd.firstVertex, cmd.firstInstance);
					}
					hasDrawCommands = true;
					break;
				}
				case CommandType::Dispatch: {
					// TODO: Push root data pointer, dispatch compute
					const auto& cmd = commandList.GetDispatch(i);
					commandBufferHandle.dispatch(cmd.groupCountX, cmd.groupCountY, cmd.groupCountZ);
					break;
				}
				case CommandType::DrawMeshTasks: {
					const auto& cmd = commandList.GetDrawMeshTasks(i);
					// Push root constants for mesh shader
					VulkanBindlessLayout::RootConstants meshRootConstants;
					meshRootConstants.vertexData = cmd.meshData;
					meshRootConstants.pixelData = cmd.pixelData;
					
					// Must include ALL stages from the layout to satisfy Vulkan spec
					commandBufferHandle.pushConstants(
						pipelineLayout,
						vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment | 
						vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eMeshEXT | 
						vk::ShaderStageFlagBits::eTaskEXT,
						0,
						sizeof(VulkanBindlessLayout::RootConstants),
						&meshRootConstants
					);
					commandBufferHandle.drawMeshTasksEXT(cmd.groupCountX, cmd.groupCountY, cmd.groupCountZ);
					hasDrawCommands = true;
					break;
				}
				case CommandType::DrawMeshTasksIndirect: {
					const auto& cmd = commandList.GetDrawMeshTasksIndirect(i);
					// Push root constants for mesh shader
					VulkanBindlessLayout::RootConstants meshIndirectRootConstants;
					meshIndirectRootConstants.vertexData = cmd.meshData;
					meshIndirectRootConstants.pixelData = cmd.pixelData;
					
					// Must include ALL stages from the layout to satisfy Vulkan spec
					commandBufferHandle.pushConstants(
						pipelineLayout,
						vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment | 
						vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eMeshEXT | 
						vk::ShaderStageFlagBits::eTaskEXT,
						0,
						sizeof(VulkanBindlessLayout::RootConstants),
						&meshIndirectRootConstants
					);
					// TODO: Implement indirect buffer support
					// commandBufferHandle.drawMeshTasksIndirectEXT(buffer, offset, drawCount, stride);
					hasDrawCommands = true;
					break;
				}
				case CommandType::SetDepthStencilState: {
					// TODO: Use vkCmdSetDepthTestEnable, vkCmdSetDepthWriteEnable, etc.
					// (VK_EXT_extended_dynamic_state)
					break;
				}
				case CommandType::SetBlendState: {
					// TODO: Use vkCmdSetColorBlendEnableEXT, vkCmdSetColorBlendEquationEXT, etc.
					// (VK_EXT_extended_dynamic_state3)
					break;
				}
				case CommandType::Barrier: {
					// TODO: Convert BarrierCommand to vk::MemoryBarrier2
					break;
				}
				default:
					// Other command types handled elsewhere or not yet implemented
					break;
			}
		}
		
		// Fallback: if no draw commands in list, draw default triangle (shader-generated)
		if (!hasDrawCommands && !isMeshPipeline) {
			commandBufferHandle.draw(3, 1, 0, 0);
		}
	}

	// End this render pass
	commandBufferHandle.endRenderPass();
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::FinishPass(
	SurfaceData<SchedulerType>& surfaceData,
	FrameData<SchedulerType>& frameData,
	const vk::CommandBuffer& commandBufferHandle,
	bool isLastPass)
{
	// =====================================================================
	// LAST PASS ONLY: End command buffer, submit with semaphores
	// =====================================================================
	if (isLastPass) {
		// End command buffer
		commandBufferHandle.end();

		// Submit command buffer using synchronization2 with timeline semaphores
		// Wait on binary semaphore from swapchain acquire
		vk::SemaphoreSubmitInfo waitSemaphoreInfo;
		waitSemaphoreInfo.semaphore = frameData.imageAvailableSemaphore->Handle();
		waitSemaphoreInfo.stageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
		waitSemaphoreInfo.value = 0;  // Binary semaphore
		waitSemaphoreInfo.deviceIndex = 0;

		// Signal both binary (for present) and timeline (for frame sync) semaphores
		std::array<vk::SemaphoreSubmitInfo, 2> signalSemaphoreInfos;

		// Binary semaphore for presentation
		signalSemaphoreInfos[0].semaphore = frameData.renderFinishedSemaphore->Handle();
		signalSemaphoreInfos[0].stageMask = vk::PipelineStageFlagBits2::eAllCommands;
		signalSemaphoreInfos[0].value = 0;  // Binary semaphore
		signalSemaphoreInfos[0].deviceIndex = 0;

		// Timeline semaphore for CPU-GPU frame sync
		signalSemaphoreInfos[1].semaphore = frameData.frameTimeline->Handle();
		signalSemaphoreInfos[1].stageMask = vk::PipelineStageFlagBits2::eAllCommands;
		signalSemaphoreInfos[1].value = frameData.timelineValue;  // Timeline value
		signalSemaphoreInfos[1].deviceIndex = 0;

		vk::CommandBufferSubmitInfo commandBufferInfo;
		commandBufferInfo.commandBuffer = commandBufferHandle;
		commandBufferInfo.deviceMask = 0;

		vk::SubmitInfo2 submitInfo;
		submitInfo.waitSemaphoreInfoCount = 1;
		submitInfo.pWaitSemaphoreInfos = &waitSemaphoreInfo;
		submitInfo.commandBufferInfoCount = 1;
		submitInfo.pCommandBufferInfos = &commandBufferInfo;
		submitInfo.signalSemaphoreInfoCount = static_cast<std::uint32_t>(signalSemaphoreInfos.size());
		submitInfo.pSignalSemaphoreInfos = signalSemaphoreInfos.data();

		auto graphicsQueues = devices_[0].GraphicsQueues();
		if (!graphicsQueues.empty()) {
			graphicsQueues[0].Handle().submit2(submitInfo);  // No fence needed - using timeline semaphore
			frameData.readyToPresent = true;  // Mark frame as ready for presentation
		}

		// Reset frame acquired flag for next frame
		surfaceData.frameAcquired = false;
	}
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::CreatePassInput(Entity passEntity, [[maybe_unused]] Entity resource, [[maybe_unused]] Format format)
{
	// Extract pass ID from Entity
	PassId passId;
	std::memcpy(&passId, &passEntity, sizeof(PassId));

	auto passIt = renderPasses_.find(passId);
	if (passIt == renderPasses_.end()) {
		return;
	}

	// TODO: Implement pass input attachment creation
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::CreatePassOutput(Entity passEntity, [[maybe_unused]] Entity resource, Format format)
{
	// Extract pass ID from Entity
	PassId passId;
	std::memcpy(&passId, &passEntity, sizeof(PassId));

	auto passIt = renderPasses_.find(passId);
	if (passIt == renderPasses_.end()) {
		return;
	}

	auto& passData = passIt->second;
	const std::uint32_t attachmentIndex = static_cast<std::uint32_t>(passData.attachments.size());

	vk::AttachmentDescription2KHR& attachment = passData.attachments.emplace_back();
	attachment.flags = vk::AttachmentDescriptionFlags();
	attachment.format = ConvertFormat(format);
	attachment.samples = vk::SampleCountFlagBits::e1;
	attachment.loadOp = vk::AttachmentLoadOp::eClear;
	attachment.storeOp = vk::AttachmentStoreOp::eStore;
	attachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
	attachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
	attachment.initialLayout = vk::ImageLayout::eUndefined;
	attachment.finalLayout = vk::ImageLayout::ePresentSrcKHR;

	vk::AttachmentReference2KHR colorAttachmentRef;
	colorAttachmentRef.attachment = attachmentIndex;
	colorAttachmentRef.layout = vk::ImageLayout::eColorAttachmentOptimal;
	colorAttachmentRef.aspectMask = vk::ImageAspectFlags();
}

template<SchedulerBackend SchedulerType>
Entity VulkanRasterBackend<SchedulerType>::CreateSurface(NativeSurfaceHandle nativeSurface, peri::math::Vec2<std::uint32_t> size)
{
	if (nativeSurface == 0) {
		throw std::invalid_argument("Vulkan surface handle is null");
	}
	auto surfaceHandle = vk::SurfaceKHR(reinterpret_cast<VkSurfaceKHR>(nativeSurface));
	const SurfaceId surfaceId = GenerateSurfaceId();

	// Create VulkanSurface
	VulkanSurface vulkanSurface(instance_->Handle(), surfaceHandle);

	// Create SurfaceData and insert into map
	auto [surfaceIt, inserted] = surfaces_.try_emplace(surfaceId,
		std::move(vulkanSurface), size);

	if (!inserted) {
		throw std::runtime_error("Failed to register Vulkan surface");
	}

	auto& surfaceData = surfaceIt->second;
	try {
		surfaceData.surface.UpdateFormat(devices_[0]);
		if (size.x == 0 || size.y == 0) {
			surfaceData.needsSwapchainRecreation = true;
		} else {
			auto swapChainResult = VulkanSwapChain<SchedulerType>::Create(
				devices_[0], surfaceData.surface, false, {size.x, size.y});
			if (!swapChainResult.has_value()) {
				throw std::runtime_error("Failed to create Vulkan swapchain");
			}
			surfaceData.swapChain.emplace(std::move(swapChainResult.value()));
			auto swapChainSize = surfaceData.swapChain->Size();
			CreateDepthBuffer(surfaceData.depthBuffer, {swapChainSize.width, swapChainSize.height});
		}

		surfaceData.frames.resize(frameCount);
		for (std::uint32_t i = 0; i < frameCount; ++i) {
			auto& frame = surfaceData.frames[i];
			frame.imageAvailableSemaphore.emplace(devices_[0].Logical());
			frame.renderFinishedSemaphore.emplace(devices_[0].Logical());
			frame.frameTimeline.emplace(devices_[0].Logical(), 0);
			frame.timelineValue = 0;
			frame.commandBuffer.emplace(commandPools_.back().Handle(),
				devices_[0].Logical(), vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
				vk::CommandBufferLevel::ePrimary);
		}
	} catch (...) {
		DestroyDepthBuffer(surfaceData.depthBuffer);
		surfaces_.erase(surfaceIt);
		throw;
	}

	// Return surface ID as Entity
	Entity surfaceEntity;
	std::memcpy(&surfaceEntity, &surfaceId, sizeof(SurfaceId));
	return surfaceEntity;
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::UpdateSurface(Entity surfaceEntity, peri::math::Vec2<std::uint32_t> size)
{
	// Extract surface ID from Entity
	SurfaceId surfaceId;
	std::memcpy(&surfaceId, &surfaceEntity, sizeof(SurfaceId));

	auto surfaceIt = surfaces_.find(surfaceId);
	if (surfaceIt == surfaces_.end()) {
		return;
	}

	auto& surfaceData = surfaceIt->second;
	surfaceData.size = size;

	surfaceData.needsSwapchainRecreation = true;
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::RemoveSurface(Entity surfaceEntity)
{
	// Extract surface ID from Entity
	SurfaceId surfaceId;
	std::memcpy(&surfaceId, &surfaceEntity, sizeof(SurfaceId));

	// Wait for device to be idle before destroying surface
	if (!devices_.empty()) {
		devices_[0].Synchronize();
	}

	// Destroy depth buffer before removing surface
	auto surfaceIt = surfaces_.find(surfaceId);
	if (surfaceIt != surfaces_.end()) {
		surfaceIt->second.swapchainFramebuffers.clear();
		DestroyDepthBuffer(surfaceIt->second.depthBuffer);
	}

	for (auto& [passId, pass] : renderPasses_) {
		auto& attached = pass.attachedSurfaces;
		attached.erase(std::remove(attached.begin(), attached.end(), surfaceId), attached.end());
	}
	surfaces_.erase(surfaceId);
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::AttachSurface(Entity renderPassEntity, Entity surfaceEntity)
{
	// Extract IDs from Entities
	PassId passId;
	std::memcpy(&passId, &renderPassEntity, sizeof(PassId));

	SurfaceId surfaceId;
	std::memcpy(&surfaceId, &surfaceEntity, sizeof(SurfaceId));

	auto passIt = renderPasses_.find(passId);
	auto surfaceIt = surfaces_.find(surfaceId);

	if (passIt == renderPasses_.end() || surfaceIt == surfaces_.end()) {
		return;
	}

	auto& passData = passIt->second;
	auto& surfaceData = surfaceIt->second;

	// Check if already attached
	for (const auto& attached : passData.attachedSurfaces) {
		if (attached == surfaceId) {
			return;  // Already attached, don't recreate framebuffers
		}
	}

	// Add surface to pass's attached surfaces
	passData.attachedSurfaces.push_back(surfaceId);

	// Create framebuffers for this surface if render pass exists
	// Only create if we don't already have framebuffers
	if (passData.renderPass.has_value() && surfaceData.swapChain.has_value() 
		&& surfaceData.swapchainFramebuffers.empty()) {
		auto& swapChain = surfaceData.swapChain.value();
		auto imageViews = swapChain.ImageViews();
		auto swapChainSize = swapChain.Size();

		// Ensure depth buffer exists and matches swapchain size
		CreateDepthBuffer(surfaceData.depthBuffer, {swapChainSize.width, swapChainSize.height});

		// Create framebuffers for each swapchain image with color + depth attachments
		for (std::size_t i = 0; i < imageViews.size(); ++i) {
			std::vector<vk::ImageView> attachments = {imageViews[i]};
			// Add depth attachment if available
			if (surfaceData.depthBuffer.IsValid()) {
				attachments.push_back(surfaceData.depthBuffer.view);
			}
			surfaceData.swapchainFramebuffers.emplace_back(
				devices_[0].Logical(),
				attachments,
				passData.renderPass.value(),
				swapChainSize);
		}
	}
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::DetachSurface(Entity renderPassEntity, Entity surfaceEntity)
{
	// Extract IDs from Entities
	PassId passId;
	std::memcpy(&passId, &renderPassEntity, sizeof(PassId));

	SurfaceId surfaceId;
	std::memcpy(&surfaceId, &surfaceEntity, sizeof(SurfaceId));

	auto passIt = renderPasses_.find(passId);
	if (passIt == renderPasses_.end()) {
		return;
	}

	auto& attachedSurfaces = passIt->second.attachedSurfaces;
	attachedSurfaces.erase(
		std::remove(attachedSurfaces.begin(), attachedSurfaces.end(), surfaceId),
		attachedSurfaces.end());
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::Compile(CommandList&)
{
}

// Convert BufferUsage flags to Vulkan buffer usage flags
constexpr vk::BufferUsageFlags ToVulkanBufferUsage(BufferUsage usage) {
	vk::BufferUsageFlags flags;
	if (HasBufferUsage(usage, BufferUsage::Vertex)) {
		flags |= vk::BufferUsageFlagBits::eVertexBuffer;
	}
	if (HasBufferUsage(usage, BufferUsage::Index)) {
		flags |= vk::BufferUsageFlagBits::eIndexBuffer;
	}
	if (HasBufferUsage(usage, BufferUsage::Uniform)) {
		flags |= vk::BufferUsageFlagBits::eUniformBuffer;
	}
	if (HasBufferUsage(usage, BufferUsage::Storage)) {
		flags |= vk::BufferUsageFlagBits::eStorageBuffer;
	}
	if (HasBufferUsage(usage, BufferUsage::TransferSrc)) {
		flags |= vk::BufferUsageFlagBits::eTransferSrc;
	}
	if (HasBufferUsage(usage, BufferUsage::TransferDst)) {
		flags |= vk::BufferUsageFlagBits::eTransferDst;
	}
	return flags;
}

template<SchedulerBackend SchedulerType>
GPUBufferHandle VulkanRasterBackend<SchedulerType>::CreateBuffer(const BufferDesc& desc)
{
	if (desc.size == 0) {
		return 0;  // Invalid size
	}

	auto& device = devices_[0];
	auto& allocator = device.Allocator();

	// Convert usage flags - always add TransferDst for device-local buffers
	vk::BufferUsageFlags vkUsage = ToVulkanBufferUsage(desc.usage);
	if (desc.memory == BufferMemory::DeviceLocal) {
		vkUsage |= vk::BufferUsageFlagBits::eTransferDst;
	}
	
	// Add ShaderDeviceAddress for bindless/BDA access
	const bool needsDeviceAddress = HasBufferUsage(desc.usage, BufferUsage::ShaderDeviceAddress);
	if (needsDeviceAddress) {
		vkUsage |= vk::BufferUsageFlagBits::eShaderDeviceAddress;
	}

	// Set up VMA allocation based on memory type
	VulkanAllocationCreateInfo allocInfo;
	switch (desc.memory) {
		case BufferMemory::DeviceLocal:
			allocInfo.usage = MemoryUsage::GpuOnly;
			allocInfo.mapped = false;
			break;
		case BufferMemory::HostVisible:
			allocInfo.usage = MemoryUsage::CpuToGpu;
			allocInfo.mapped = true;
			break;
		case BufferMemory::HostCached:
			allocInfo.usage = MemoryUsage::GpuToCpu;
			allocInfo.mapped = true;
			break;
	}

	auto bufferResult = allocator.CreateBuffer(desc.size, vkUsage, allocInfo);
	if (!bufferResult.has_value()) {
		return 0;  // Failed to create buffer
	}

	// Generate buffer ID and store data
	const BufferId bufferId = GenerateBufferId();
	
	BufferData bufferData;
	bufferData.buffer = bufferResult.value().buffer;
	bufferData.allocation = bufferResult.value().allocation;
	bufferData.size = desc.size;
	bufferData.usage = desc.usage;
	bufferData.memory = desc.memory;
	bufferData.mappedPtr = bufferResult.value().mappedData;
	
	// Query GPU device address if requested
	if (needsDeviceAddress) {
		vk::BufferDeviceAddressInfo addressInfo{};
		addressInfo.buffer = bufferData.buffer;
		bufferData.gpuAddress = device.Logical().getBufferAddress(addressInfo);
	}

	buffers_.emplace(bufferId, std::move(bufferData));

	return static_cast<GPUBufferHandle>(bufferId);
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::DestroyBuffer(GPUBufferHandle handle)
{
	const BufferId bufferId = static_cast<BufferId>(handle);
	auto bufferIt = buffers_.find(bufferId);
	if (bufferIt == buffers_.end()) {
		return;  // Invalid handle
	}

	auto& bufferData = bufferIt->second;
	auto& device = devices_[0];
	auto& allocator = device.Allocator();

	// Destroy buffer and free memory
	if (bufferData.buffer) {
		allocator.DestroyBuffer(bufferData.buffer, bufferData.allocation);
	}

	buffers_.erase(bufferIt);
}

template<SchedulerBackend SchedulerType>
GPUDeviceAddress VulkanRasterBackend<SchedulerType>::GetBufferGPUAddress(GPUBufferHandle handle)
{
	const BufferId bufferId = static_cast<BufferId>(handle);
	auto bufferIt = buffers_.find(bufferId);
	if (bufferIt == buffers_.end()) {
		return InvalidGPUAddress;  // Invalid handle
	}
	return bufferIt->second.gpuAddress;
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::UploadBufferData(GPUBufferHandle handle, 
	const void* data, std::size_t size, std::size_t offset)
{
	const BufferId bufferId = static_cast<BufferId>(handle);
	auto bufferIt = buffers_.find(bufferId);
	if (bufferIt == buffers_.end()) {
		return;  // Invalid handle
	}

	auto& bufferData = bufferIt->second;
	if (offset + size > bufferData.size) {
		return;  // Out of bounds
	}

	auto& device = devices_[0];
	auto& allocator = device.Allocator();

	// For host-visible buffers, write directly
	if (bufferData.memory != BufferMemory::DeviceLocal) {
		if (bufferData.mappedPtr) {
			std::memcpy(static_cast<char*>(bufferData.mappedPtr) + offset, data, size);
			// Flush if not cached
			if (bufferData.memory == BufferMemory::HostVisible) {
				std::ignore = allocator.FlushAllocation(bufferData.allocation, offset, size);
			}
		}
		return;
	}

	// For device-local buffers, use staging buffer + transfer queue
	// Create staging buffer if needed
	if (!stagingBuffer_.has_value() || stagingBuffer_->size < size) {
		if (stagingBuffer_.has_value()) {
			allocator.DestroyBuffer(stagingBuffer_->buffer, stagingBuffer_->allocation);
		}

		const std::size_t stagingSize = std::max(size, stagingBufferSize_);

		VulkanAllocationCreateInfo stagingAllocInfo;
		stagingAllocInfo.usage = MemoryUsage::CpuToGpu;
		stagingAllocInfo.mapped = true;

		auto stagingResult = allocator.CreateBuffer(stagingSize, 
			vk::BufferUsageFlagBits::eTransferSrc, stagingAllocInfo);
		if (!stagingResult.has_value()) {
			return;  // Failed to create staging buffer
		}

		BufferData stagingData;
		stagingData.buffer = stagingResult.value().buffer;
		stagingData.allocation = stagingResult.value().allocation;
		stagingData.size = stagingSize;
		stagingData.memory = BufferMemory::HostVisible;
		stagingData.mappedPtr = stagingResult.value().mappedData;
		stagingBuffer_.emplace(std::move(stagingData));
	}

	// Copy data to staging buffer
	std::memcpy(stagingBuffer_->mappedPtr, data, size);
	if (!allocator.FlushAllocation(stagingBuffer_->allocation, 0, size)) {
		return;  // Staged data would not be visible to the transfer
	}

	// Use graphics queue for transfers since our command pool is created for graphics queue family
	// TODO: Create separate transfer command pool for async transfers on dedicated transfer queue
	auto graphicsQueues = device.GraphicsQueues();
	
	if (graphicsQueues.empty()) {
		return;  // No queue available
	}
	
	VulkanQueue* queue = &graphicsQueues[0];

	// Create a one-time command buffer for the transfer
	// Use the first command pool which is created for the graphics queue family
	VulkanCommandBuffer transferCmd(commandPools_[0].Handle(),
		device.Logical(), vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
		vk::CommandBufferLevel::ePrimary);

	vk::CommandBufferBeginInfo beginInfo;
	beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
	transferCmd.Handle().begin(beginInfo);

	vk::BufferCopy copyRegion;
	copyRegion.srcOffset = 0;
	copyRegion.dstOffset = offset;
	copyRegion.size = size;
	transferCmd.Handle().copyBuffer(stagingBuffer_->buffer, bufferData.buffer, copyRegion);

	transferCmd.Handle().end();

	// Submit and wait (synchronous for simplicity - could be async with timeline semaphores)
	vk::CommandBufferSubmitInfo cmdInfo;
	cmdInfo.commandBuffer = transferCmd.Handle();
	cmdInfo.deviceMask = 0;

	vk::SubmitInfo2 submitInfo;
	submitInfo.commandBufferInfoCount = 1;
	submitInfo.pCommandBufferInfos = &cmdInfo;

	queue->Handle().submit2(submitInfo);
	device.Logical().waitIdle();  // Simple sync - could use fence/timeline for async
}

template<SchedulerBackend SchedulerType>
void* VulkanRasterBackend<SchedulerType>::MapBuffer(GPUBufferHandle handle)
{
	const BufferId bufferId = static_cast<BufferId>(handle);
	auto bufferIt = buffers_.find(bufferId);
	if (bufferIt == buffers_.end()) {
		return nullptr;  // Invalid handle
	}

	auto& bufferData = bufferIt->second;
	
	// Device-local buffers cannot be mapped
	if (bufferData.memory == BufferMemory::DeviceLocal) {
		return nullptr;
	}

	return bufferData.mappedPtr;
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::UnmapBuffer([[maybe_unused]] GPUBufferHandle handle)
{
	// Our buffers are persistently mapped, so nothing to do
	// This exists for API completeness and future flexibility
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::FlushBuffer(GPUBufferHandle handle, 
	std::size_t offset, std::size_t size)
{
	const BufferId bufferId = static_cast<BufferId>(handle);
	auto bufferIt = buffers_.find(bufferId);
	if (bufferIt == buffers_.end()) {
		return;  // Invalid handle
	}

	auto& bufferData = bufferIt->second;
	
	// Device-local buffers don't need flushing
	if (bufferData.memory == BufferMemory::DeviceLocal) {
		return;
	}

	auto& device = devices_[0];
	auto& allocator = device.Allocator();

	// Clamp size to buffer size
	if (size == std::numeric_limits<std::size_t>::max()) {
		size = bufferData.size - offset;
	}

	std::ignore = allocator.FlushAllocation(bufferData.allocation, offset, size);
}

template<SchedulerBackend SchedulerType>
const VulkanInstance& VulkanRasterBackend<SchedulerType>::Instance() const
{

	return *instance_;
}

template<SchedulerBackend SchedulerType>
std::uint64_t VulkanRasterBackend<SchedulerType>::InstanceHandle() const
{
	return reinterpret_cast<std::uint64_t>(static_cast<VkInstance>(instance_->Handle()));
}

template<SchedulerBackend SchedulerType>
vk::Device VulkanRasterBackend<SchedulerType>::DeviceHandle() const
{
	return devices_[0].Logical();
}

template<SchedulerBackend SchedulerType>
std::uint64_t VulkanRasterBackend<SchedulerType>::DeviceIdentity() const
{
	return reinterpret_cast<std::uintptr_t>(static_cast<VkDevice>(devices_[0].Logical()));
}

template<SchedulerBackend SchedulerType>
vk::PhysicalDevice VulkanRasterBackend<SchedulerType>::PhysicalDeviceHandle() const
{
	return devices_[0].Physical();
}

template<SchedulerBackend SchedulerType>
std::uint32_t VulkanRasterBackend<SchedulerType>::GraphicsQueueFamily() const
{
	auto family = devices_[0].HighFamilyIndex();
	if (!family) {
		throw std::runtime_error("No Vulkan graphics queue family");
	}
	return *family;
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::Draw(DrawCommand& command, vk::CommandBuffer& commandBuffer)
{

	/*vk::Rect2D scissorRect;

	scissorRect.offset.x = command.scissorOffset.x;
	scissorRect.offset.y = command.scissorOffset.y;
	scissorRect.extent.width = command.scissorExtent.x;
	scissorRect.extent.height = command.scissorExtent.y;

	commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline_->GetPipeline());

	vk::Buffer vertexBuffers[] = {command.vertexBuffer};
	vk::DeviceSize offsets[] = {0};

	commandBuffer.bindVertexBuffers(0, 1, vertexBuffers, offsets);
	commandBuffer.bindIndexBuffer(command.indexBuffer, 0, vk::IndexType::eUint16);


	commandBuffer.setScissor(0, 1, &scissorRect);
	commandBuffer.drawIndexed(command.elementSize, 1, command.indexOffset, command.vertexOffset,
	0);*/
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::UpdateBuffer(UpdateBufferCommand&, vk::CommandBuffer& commandBuffer)
{
	// TODO: Implement buffer update
}

template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::CopyBuffer(CopyBufferCommand&, vk::CommandBuffer& commandBuffer)
{
	// TODO: Implement buffer copy
}


template<SchedulerBackend SchedulerType>
vk::Format VulkanRasterBackend<SchedulerType>::ConvertFormat(Format format)
{
	switch (format) {
		case Format::RGBA:
			return vk::Format::eR8G8B8A8Srgb;
		case Format::D32_FLOAT:
			return vk::Format::eD32Sfloat;
		case Format::D24_UNORM_S8_UINT:
			return vk::Format::eD24UnormS8Uint;
		case Format::D16_UNORM:
			return vk::Format::eD16Unorm;
		default:
			// TODO: Implement all format conversions
			return vk::Format::eUndefined;
	}
}

// Create depth buffer for a surface
template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::CreateDepthBuffer(DepthBuffer& depth, peri::math::Vec2<std::uint32_t> size)
{
	// Don't recreate if size matches
	if (depth.IsValid() &&
	    depth.size.x == size.x &&
	    depth.size.y == size.y) {
		return;
	}
	
	// Destroy existing depth buffer if any
	DestroyDepthBuffer(depth);
	
	auto& device = devices_[0];
	auto& allocator = device.Allocator();
	
	// Create depth image
	vk::ImageCreateInfo imageInfo;
	imageInfo.imageType = vk::ImageType::e2D;
	imageInfo.format = vk::Format::eD32Sfloat;  // D32 for best precision
	imageInfo.extent.width = size.x;
	imageInfo.extent.height = size.y;
	imageInfo.extent.depth = 1;
	imageInfo.mipLevels = 1;
	imageInfo.arrayLayers = 1;
	imageInfo.samples = vk::SampleCountFlagBits::e1;
	imageInfo.tiling = vk::ImageTiling::eOptimal;
	imageInfo.usage = vk::ImageUsageFlagBits::eDepthStencilAttachment;
	imageInfo.sharingMode = vk::SharingMode::eExclusive;
	imageInfo.initialLayout = vk::ImageLayout::eUndefined;
	
	VulkanAllocationCreateInfo allocInfo;
	allocInfo.usage = MemoryUsage::GpuOnly;
	
	auto imageResult = allocator.CreateImage(imageInfo, allocInfo);
	if (!imageResult.has_value()) {
		throw std::runtime_error("Failed to allocate Vulkan depth image");
	}
	
	depth.image = imageResult.value().image;
	depth.allocation = imageResult.value().allocation;
	depth.format = vk::Format::eD32Sfloat;
	depth.size = size;
	
	// Create depth image view
	vk::ImageViewCreateInfo viewInfo;
	viewInfo.image = depth.image;
	viewInfo.viewType = vk::ImageViewType::e2D;
	viewInfo.format = vk::Format::eD32Sfloat;
	viewInfo.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eDepth;
	viewInfo.subresourceRange.baseMipLevel = 0;
	viewInfo.subresourceRange.levelCount = 1;
	viewInfo.subresourceRange.baseArrayLayer = 0;
	viewInfo.subresourceRange.layerCount = 1;
	
	depth.view = device.Logical().createImageView(viewInfo);
}

// Destroy depth buffer resources
template<SchedulerBackend SchedulerType>
void VulkanRasterBackend<SchedulerType>::DestroyDepthBuffer(DepthBuffer& depth)
{
	if (!depth.image && !depth.view) {
		return;
	}
	
	auto& device = devices_[0];
	auto& allocator = device.Allocator();
	
	// Destroy image view
	if (depth.view) {
		device.Logical().destroyImageView(depth.view);
		depth.view = nullptr;
	}
	
	// Destroy image and free memory
	if (depth.image) {
		allocator.DestroyImage(depth.image, depth.allocation);
		depth.image = nullptr;
		depth.allocation = nullptr;
	}
	
	depth.size = {0, 0};
}
