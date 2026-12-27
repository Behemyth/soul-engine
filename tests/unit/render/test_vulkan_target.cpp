#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

import std;
import vulkan;
import synodic.periapsis;
import synodic.soul.core;
import synodic.soul.raster;
import synodic.soul.raster.backend.vulkan;
import synodic.soul.render.mesh;
import synodic.soul.transput;
import synodic.soul.scheduler.backend.passthrough;
import synodic.honesty.test;

using namespace honesty::test;
using namespace honesty::test::literals;

#ifdef SOUL_TEST_QT_VULKAN_DEVICE
bool DisplayQtTarget(std::uint64_t, vk::PhysicalDevice, vk::Device, std::uint32_t, vk::Image,
	const std::function<bool(vk::CommandBuffer, bool)>&, const std::function<void()>&);
#ifdef _WIN32
bool CaptureNativeWindow(void*);
#endif
#endif

namespace
{
	void RequireValidationLayer()
	{
		if (std::getenv("SOUL_REQUIRE_VULKAN_VALIDATION")) {
			const auto layers = vk::enumerateInstanceLayerProperties();
			if (std::ranges::none_of(layers, [](const vk::LayerProperties& layer) {
				return std::string_view(layer.layerName.data()) == "VK_LAYER_KHRONOS_validation";
			})) {
				throw std::runtime_error("Vulkan validation layer is required");
			}
		}
	}

	template<typename Function>
	bool ThrowsLogicError(Function&& function)
	{
		try {
			function();
		} catch (const std::logic_error&) {
			return true;
		}
		return false;
	}

	std::uint32_t FindMemoryType(vk::PhysicalDevice physical, std::uint32_t bits, vk::MemoryPropertyFlags flags)
	{
		const auto properties = physical.getMemoryProperties();
		for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
			if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags) {
				return i;
			}
		}
		throw std::runtime_error("No compatible Vulkan memory type");
	}

	Suite SUITE("vulkan_target", [](const Fixture&) -> Generator {
		co_yield "rejects_missing_shader_directory"_test = [](const Requirements& requirements) {
			Property<std::uint32_t> threadCount(1);
			PassthroughSchedulerBackend scheduler(threadCount);
			VulkanRasterBackend<PassthroughSchedulerBackend> raster(
				scheduler, std::filesystem::path(SOUL_TEST_ASSET_DIR) / "triangle.gltf");
			bool failed = false;
			try {
				raster.CreateTargetPass(ShaderSet{}, [](Entity) {}, vk::Format::eR8G8B8A8Unorm);
			} catch (const std::runtime_error& error) {
				failed = std::string_view(error.what()).find("No shader pipeline") != std::string_view::npos;
			}
			requirements.Expect(failed);
			failed = false;
			try {
				raster.CreatePass(ShaderSet{}, [](Entity) {});
			} catch (const std::runtime_error& error) {
				failed = std::string_view(error.what()).find("No shader pipeline") != std::string_view::npos;
			}
			requirements.Expect(failed);
		};

		co_yield "resizes_swapchain"_test = [](const Requirements& requirements) {
			if (!SDL_Init(SDL_INIT_VIDEO)) {
				throw std::runtime_error(SDL_GetError());
			}
			struct SDLShutdown { ~SDLShutdown() { SDL_Quit(); } } shutdown;
			std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
				SDL_CreateWindow("Soul swapchain resize test", 64, 64, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE),
				SDL_DestroyWindow);
			if (!window) {
				throw std::runtime_error(SDL_GetError());
			}
			Property<std::uint32_t> threadCount(1);
			PassthroughSchedulerBackend scheduler(threadCount);
			VulkanRasterBackend<PassthroughSchedulerBackend> raster(scheduler);
			RequireValidationLayer();
#ifdef _WIN32
			auto nativeWindow = SDL_GetPointerProperty(
				SDL_GetWindowProperties(window.get()), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
			auto nativeSurface = synodic::soul::vulkan::CreateNativeWindowSurface(
				raster.InstanceHandle(), reinterpret_cast<std::uintptr_t>(nativeWindow));
#else
			VkSurfaceKHR rawSurface = nullptr;
			if (!SDL_Vulkan_CreateSurface(window.get(), reinterpret_cast<VkInstance>(raster.InstanceHandle()),
				nullptr, &rawSurface)) {
				throw std::runtime_error(SDL_GetError());
			}
			auto nativeSurface = reinterpret_cast<NativeSurfaceHandle>(rawSurface);
#endif
			auto surface = raster.CreateSurface(nativeSurface, {0, 0});
			auto pass = raster.CreatePass(ShaderSet{}, [](Entity) {});
			raster.AttachSurface(pass, surface);
			auto loaded = synodic::soul::gltf::LoadMesh(
				std::filesystem::path(SOUL_TEST_ASSET_DIR) / "triangle.gltf");
			if (!loaded) {
				throw std::runtime_error("Triangle glTF load failed: " + loaded.error().message());
			}
			auto imported = std::make_shared<const synodic::soul::mesh::LoadedMesh>(std::move(*loaded));
			synodic::soul::mesh::MeshPreview meshPreview(raster);
			meshPreview.SetAsset(std::shared_ptr<const MeshData>(imported, &imported->data));
			auto* allocator = raster.GetFrameAllocator();
			if (!allocator) {
				throw std::runtime_error("Frame allocator unavailable");
			}
			auto identity = peri::math::Mat4<float>{
				1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
			auto view = peri::math::LookAt(
				peri::math::Vec3<float>{0, 1.5f, 3}, peri::math::Vec3<float>{0, 0, 0},
				peri::math::Vec3<float>{0, 1, 0});
			auto projection = peri::math::Perspective(0.785398f, 1.0f, 0.1f, 100.0f);
			synodic::soul::mesh::PreviewParameters preview{
				projection * view * identity, identity, identity, {0, 1.5f, 3}, {1, 0.2f, 0.2f, 1}};
			CommandList draw;
			meshPreview.Record(*allocator, preview, draw);
			raster.UpdateSurface(surface, {64, 64});
			raster.ExecutePass(pass, surface, draw);
			raster.Present();
			raster.UpdateSurface(surface, {0, 0});
			raster.ExecutePass(pass, surface, draw);
			raster.Present();
			requirements.Expect(SDL_SetWindowSize(window.get(), 128, 96));
			requirements.Expect(SDL_SyncWindow(window.get()));
			int width = 0, height = 0;
			requirements.Expect(SDL_GetWindowSizeInPixels(window.get(), &width, &height));
			requirements.Expect(width > 0 && height > 0);
			raster.UpdateSurface(surface, {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)});
			for (int i = 0; i < 4; ++i) {
				raster.ExecutePass(pass, surface, draw);
				raster.Present();
			}
			requirements.Expect(SDL_SetWindowSize(window.get(), 96, 128));
			requirements.Expect(SDL_SyncWindow(window.get()));
			requirements.Expect(SDL_GetWindowSizeInPixels(window.get(), &width, &height));
			raster.UpdateSurface(surface, {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)});
			raster.ExecutePass(pass, surface, draw);
			raster.Present();
#if defined(SOUL_TEST_QT_VULKAN_DEVICE) && defined(_WIN32)
			requirements.Expect(nativeWindow != nullptr && CaptureNativeWindow(nativeWindow));
#endif
			raster.RemoveSurface(surface);
		};

		co_yield "writes_supplied_image"_test = [](const Requirements& requirements) {
			Property<std::uint32_t> threadCount(1);
			PassthroughSchedulerBackend scheduler(threadCount);
			const auto* shaderDirectory = std::getenv("SOUL_TEST_SHADER_DIR");
			VulkanRasterBackend<PassthroughSchedulerBackend> raster(
				scheduler, shaderDirectory ? std::filesystem::path(shaderDirectory) : std::filesystem::path{});
			RequireValidationLayer();
			const auto device = raster.DeviceHandle();
			const auto physical = raster.PhysicalDeviceHandle();
			constexpr std::uint32_t width = 16;
			constexpr std::uint32_t height = 16;

			vk::ImageCreateInfo imageInfo;
			imageInfo.imageType = vk::ImageType::e2D;
			imageInfo.format = vk::Format::eR8G8B8A8Unorm;
			imageInfo.extent = vk::Extent3D{width, height, 1};
			imageInfo.mipLevels = 1;
			imageInfo.arrayLayers = 1;
			imageInfo.samples = vk::SampleCountFlagBits::e1;
			imageInfo.tiling = vk::ImageTiling::eOptimal;
			imageInfo.usage = vk::ImageUsageFlagBits::eColorAttachment |
				vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferSrc;
			imageInfo.initialLayout = vk::ImageLayout::eUndefined;
			vk::UniqueDeviceMemory imageMemory;
			auto image = device.createImageUnique(imageInfo);
			const auto imageRequirements = device.getImageMemoryRequirements(*image);
			vk::MemoryAllocateInfo imageAllocation;
			imageAllocation.allocationSize = imageRequirements.size;
			imageAllocation.memoryTypeIndex = FindMemoryType(physical, imageRequirements.memoryTypeBits,
				vk::MemoryPropertyFlagBits::eDeviceLocal);
			imageMemory = device.allocateMemoryUnique(imageAllocation);
			device.bindImageMemory(*image, *imageMemory, 0);

			vk::ImageViewCreateInfo viewInfo;
			viewInfo.image = *image;
			viewInfo.viewType = vk::ImageViewType::e2D;
			viewInfo.format = imageInfo.format;
			viewInfo.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
			auto view = device.createImageViewUnique(viewInfo);

			vk::BufferCreateInfo bufferInfo;
			bufferInfo.size = width * height * 4;
			bufferInfo.usage = vk::BufferUsageFlagBits::eTransferDst;
			vk::UniqueDeviceMemory bufferMemory;
			auto buffer = device.createBufferUnique(bufferInfo);
			const auto bufferRequirements = device.getBufferMemoryRequirements(*buffer);
			vk::MemoryAllocateInfo bufferAllocation;
			bufferAllocation.allocationSize = bufferRequirements.size;
			bufferAllocation.memoryTypeIndex = FindMemoryType(physical, bufferRequirements.memoryTypeBits,
				vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
			bufferMemory = device.allocateMemoryUnique(bufferAllocation);
			device.bindBufferMemory(*buffer, *bufferMemory, 0);

			ShaderSet shaders{};
			const auto pass = raster.CreateTargetPass(shaders, [](Entity) {}, imageInfo.format);
			auto leases = std::make_shared<RenderTargetLeases>();
			leases->Configure({width, height, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1,
				raster.DeviceIdentity()}, 1);
			auto lease = leases->Acquire().value();
			requirements.Expect(ThrowsLogicError([&] {
				raster.CreateTarget(pass, {device, *image, *view, {width + 1, height}, imageInfo.format},
					leases, lease);
			}));
			requirements.Expect(ThrowsLogicError([&] {
				raster.CreateTarget(pass, {{}, *image, *view, {width, height}, imageInfo.format}, leases, lease);
			}));
			auto otherDevice = std::make_shared<RenderTargetLeases>();
			otherDevice->Configure({width, height, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1,
				raster.DeviceIdentity() ^ 1}, 1);
			const auto otherLease = otherDevice->Acquire().value();
			requirements.Expect(ThrowsLogicError([&] {
				raster.CreateTarget(pass, {device, *image, *view, {width, height}, imageInfo.format},
					otherDevice, otherLease);
			}));
			otherDevice->Cancel(otherLease);
			const auto target = raster.CreateTarget(pass, {device, *image, *view, {width, height}, imageInfo.format},
				leases, lease);
			requirements.Expect(ThrowsLogicError([&] { raster.RemoveTarget(target); }));
			vk::CommandPoolCreateInfo poolInfo;
			poolInfo.queueFamilyIndex = raster.GraphicsQueueFamily();
			poolInfo.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
			auto pool = device.createCommandPoolUnique(poolInfo);
			vk::CommandBufferAllocateInfo commandInfo;
			commandInfo.commandPool = *pool;
			commandInfo.level = vk::CommandBufferLevel::ePrimary;
			commandInfo.commandBufferCount = 1;
			auto commandBuffers = device.allocateCommandBuffersUnique(commandInfo);
			auto commands = *commandBuffers[0];
			CommandList draw;
			DrawMeshTasksCommand noDraw{};
			noDraw.groupCountX = 0;
			noDraw.groupCountY = 1;
			noDraw.groupCountZ = 1;
			draw.DrawMeshTasks(noDraw);
			auto queue = device.getQueue(raster.GraphicsQueueFamily(), 0);
			requirements.Expect(ThrowsLogicError([&] {
				raster.RecordTarget(pass, target, lease, commands, vk::ImageLayout::eGeneral, draw);
			}));
			auto render = [&](CommandList& list, vk::ImageLayout previousLayout) {
				commands.begin(vk::CommandBufferBeginInfo{});
				raster.RecordTarget(pass, target, lease, commands, previousLayout, list);
				vk::ImageMemoryBarrier2 barrier;
				barrier.srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
				barrier.srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite;
				barrier.dstStageMask = vk::PipelineStageFlagBits2::eTransfer;
				barrier.dstAccessMask = vk::AccessFlagBits2::eTransferRead;
				barrier.oldLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
				barrier.newLayout = vk::ImageLayout::eTransferSrcOptimal;
				barrier.srcQueueFamilyIndex = std::numeric_limits<std::uint32_t>::max();
				barrier.dstQueueFamilyIndex = std::numeric_limits<std::uint32_t>::max();
				barrier.image = *image;
				barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
				vk::DependencyInfo dependency;
				dependency.imageMemoryBarrierCount = 1;
				dependency.pImageMemoryBarriers = &barrier;
				commands.pipelineBarrier2(dependency);
				vk::BufferImageCopy copy;
				copy.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
				copy.imageExtent = vk::Extent3D{width, height, 1};
				commands.copyImageToBuffer(*image, vk::ImageLayout::eTransferSrcOptimal, *buffer, copy);
				barrier.srcStageMask = vk::PipelineStageFlagBits2::eTransfer;
				barrier.srcAccessMask = vk::AccessFlagBits2::eTransferRead;
				barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
				barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
				barrier.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
				barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
				commands.pipelineBarrier2(dependency);
				commands.end();
				vk::SubmitInfo submit;
				submit.commandBufferCount = 1;
				submit.pCommandBuffers = &commands;
				queue.submit(submit);
				queue.waitIdle();
				leases->Publish(lease);
				leases->Present(lease);
				leases->Release(lease);
			};
			render(draw, vk::ImageLayout::eUndefined);
			auto* pixels = static_cast<const std::uint8_t*>(device.mapMemory(*bufferMemory, 0, bufferInfo.size));
			requirements.Expect(pixels[0] == 0 && pixels[1] == 0 && pixels[2] == 51 && pixels[3] == 255);
			device.unmapMemory(*bufferMemory);

			synodic::soul::mesh::MeshPreview meshPreview(raster);
			meshPreview.SetAsset(std::make_shared<const MeshData>(GenerateCube(1.0f)));
			auto* allocator = raster.GetFrameAllocator();
			if (!allocator) {
				throw std::runtime_error("Frame allocator unavailable");
			}
			auto identity = peri::math::Mat4<float>{
				1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
			auto viewMatrix = peri::math::LookAt(
				peri::math::Vec3<float>{0, 1.5f, 3}, peri::math::Vec3<float>{0, 0, 0},
				peri::math::Vec3<float>{0, 1, 0});
			auto projection = peri::math::Perspective(0.785398f, 1.0f, 0.1f, 100.0f);
			synodic::soul::mesh::PreviewParameters preview{
				projection * viewMatrix * identity, identity, identity, {0, 1.5f, 3}, {1, 0.2f, 0.2f, 1}};
			CommandList meshCommands;
			requirements.Expect(ThrowsLogicError([&] {
				synodic::soul::mesh::RecordPreview(*allocator, {}, preview, meshCommands);
			}));
			synodic::soul::mesh::GPUMeshletMesh invalidMesh;
			invalidMesh.vertexBuffer = 1;
			invalidMesh.vertexIndexBuffer = 1;
			invalidMesh.primitiveIndexBuffer = 1;
			invalidMesh.meshletBuffer = 1;
			invalidMesh.meshletCount = 1;
			requirements.Expect(ThrowsLogicError([&] {
				synodic::soul::mesh::RecordPreview(*allocator, invalidMesh, preview, meshCommands);
			}));
			bool rejected = false;
			try {
				meshPreview.SetAsset(std::make_shared<const MeshData>());
			} catch (const std::runtime_error&) {
				rejected = true;
			}
			requirements.Expect(rejected);
			meshPreview.Record(*allocator, preview, meshCommands);
			commands.reset();
			const auto oldLease = lease;
			lease = leases->Acquire().value();
			requirements.Expect(ThrowsLogicError([&] {
				raster.RecordTarget(pass, target, oldLease, commands, vk::ImageLayout::eShaderReadOnlyOptimal, draw);
			}));
			render(meshCommands, vk::ImageLayout::eShaderReadOnlyOptimal);
			pixels = static_cast<const std::uint8_t*>(device.mapMemory(*bufferMemory, 0, bufferInfo.size));
			std::size_t changedPixels = 0;
			for (std::size_t offset = 0; offset < bufferInfo.size; offset += 4) {
				if (pixels[offset] != 0 || pixels[offset + 1] != 0 ||
					pixels[offset + 2] != 51 || pixels[offset + 3] != 255) {
					++changedPixels;
				}
			}
			requirements.Expect(changedPixels >= 4);
			device.unmapMemory(*bufferMemory);
			auto loaded = synodic::soul::gltf::LoadMesh(
				std::filesystem::path(SOUL_TEST_ASSET_DIR) / "triangle.gltf");
			if (!loaded) {
				throw std::runtime_error("Triangle glTF load failed: " + loaded.error().message());
			}
			auto imported = std::make_shared<const synodic::soul::mesh::LoadedMesh>(std::move(*loaded));
			meshPreview.SetAsset(std::shared_ptr<const MeshData>(imported, &imported->data));
			meshCommands.Clear();
			allocator->Reset();
			meshPreview.Record(*allocator, preview, meshCommands);
			commands.reset();
			lease = leases->Acquire().value();
			render(meshCommands, vk::ImageLayout::eShaderReadOnlyOptimal);
			pixels = static_cast<const std::uint8_t*>(device.mapMemory(*bufferMemory, 0, bufferInfo.size));
			changedPixels = 0;
			for (std::size_t offset = 0; offset < bufferInfo.size; offset += 4) {
				if (pixels[offset] != 0 || pixels[offset + 1] != 0 ||
					pixels[offset + 2] != 51 || pixels[offset + 3] != 255) {
					++changedPixels;
				}
			}
			requirements.Expect(changedPixels >= 1);
			device.unmapMemory(*bufferMemory);
			lease = leases->Acquire().value();
			commands.reset();
			commands.begin(vk::CommandBufferBeginInfo{});
			raster.RecordTarget(pass, target, lease, commands, vk::ImageLayout::eShaderReadOnlyOptimal, meshCommands);
			raster.RecordTarget(pass, target, lease, commands, vk::ImageLayout::eShaderReadOnlyOptimal, meshCommands);
			commands.end();
			vk::SubmitInfo repeatedSubmit;
			repeatedSubmit.commandBufferCount = 1;
			repeatedSubmit.pCommandBuffers = &commands;
			queue.submit(repeatedSubmit);
			queue.waitIdle();
			leases->Publish(lease);
			leases->Present(lease);
			leases->Release(lease);
#ifdef SOUL_TEST_QT_VULKAN_DEVICE
			lease = leases->Acquire().value();
			commands.reset();
			commands.begin(vk::CommandBufferBeginInfo{});
			raster.RecordTarget(pass, target, lease, commands, vk::ImageLayout::eShaderReadOnlyOptimal, meshCommands);
			commands.end();
			vk::SubmitInfo qtSubmit;
			qtSubmit.commandBufferCount = 1;
			qtSubmit.pCommandBuffers = &commands;
			queue.submit(qtSubmit);
			leases->Publish(lease);
			leases->Present(lease);
			vk::SemaphoreTypeCreateInfo timelineInfo;
			timelineInfo.semaphoreType = vk::SemaphoreType::eTimeline;
			vk::SemaphoreCreateInfo semaphoreInfo;
			semaphoreInfo.pNext = &timelineInfo;
			auto completion = device.createSemaphoreUnique(semaphoreInfo);
			std::uint64_t submitted = 0;
			const auto markSubmitted = [&] {
				vk::SemaphoreSubmitInfo signal;
				signal.semaphore = *completion;
				signal.value = ++submitted;
				signal.stageMask = vk::PipelineStageFlagBits2::eAllCommands;
				vk::SubmitInfo2 marker;
				marker.signalSemaphoreInfoCount = 1;
				marker.pSignalSemaphoreInfos = &signal;
				queue.submit2(marker);
			};
			markSubmitted();
			bool displayed;
			try {
				displayed = DisplayQtTarget(
					raster.InstanceHandle(), physical, device, raster.GraphicsQueueFamily(), *image,
					[&](vk::CommandBuffer qtCommands, bool drawMesh) -> bool {
						if (device.getSemaphoreCounterValue(*completion) < submitted)
							return false;
						leases->Release(lease);
						lease = leases->Acquire().value();
						raster.RecordTarget(pass, target, lease, qtCommands,
							vk::ImageLayout::eShaderReadOnlyOptimal, drawMesh ? meshCommands : draw);
						leases->Publish(lease);
						leases->Present(lease);
						return true;
					}, markSubmitted);
			} catch (...) {
				queue.waitIdle();
				throw;
			}
			queue.waitIdle();
			leases->Release(lease);
			requirements.Expect(displayed);
#endif
			meshPreview.SetAsset({});
			const auto oldGeneration = lease.generation;
			leases->Configure({width, height, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1,
				raster.DeviceIdentity()}, 1);
			requirements.Expect(leases->CollectRetired().empty());
			raster.RemoveTarget(target);
			const auto retired = leases->CollectRetired();
			requirements.Expect(retired.size() == 1 && retired.front() == oldGeneration);
		};
	});

	SuiteRegistrar _(SUITE);
}
