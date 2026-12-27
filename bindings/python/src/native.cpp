#include <cppaste/binding/nanobind.hpp>
#include <nanobind/stl/array.h>
#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include "../include/soul_editor_bridge.h"
#include <cstdio>

import std;
import vulkan;
import synodic.periapsis;
import synodic.cppaste.composition;
import synodic.honesty.runtime;
import synodic.soul.engine;
import synodic.soul.scheduler.backend.passthrough;
import synodic.soul.compute.backend.mock;
import synodic.soul.input.backend.mock;
import synodic.soul.raster;
import synodic.soul.raster.backend.vulkan;
import synodic.soul.render.graph.backend.standard;
import synodic.soul.window.backend.mock;
import synodic.soul.gui.backend.standard;
import synodic.soul.render.mesh;
import synodic.soul.transput;

namespace nb = nanobind;

using Resize = cppaste::MemberOperation<&MeshData::Resize>;
using IsValid = cppaste::MemberOperation<&MeshData::IsValid>;
using VertexBufferSize = cppaste::MemberOperation<&MeshData::VertexBufferSize>;
using MeshLoadOptions = synodic::soul::mesh::MeshLoadOptions;

using GetScale = cppaste::Operation<float() const, [](const MeshLoadOptions& options) { return options.scale; }>;
using SetScale = cppaste::Operation<void(float), [](MeshLoadOptions& options, float value) {
	if (!std::isfinite(value) || value <= 0)
		throw std::invalid_argument("Scale must be finite and greater than zero.");
	options.scale = value;
}>;
using GetNormals = cppaste::Operation<bool() const, [](const MeshLoadOptions& options) { return options.generateNormals; }>;
using SetNormals = cppaste::Operation<void(bool), [](MeshLoadOptions& options, bool value) {
	options.generateNormals = value;
}>;
using GetTangents = cppaste::Operation<bool() const, [](const MeshLoadOptions& options) { return options.computeTangents; }>;
using SetTangents = cppaste::Operation<void(bool), [](MeshLoadOptions& options, bool value) {
	options.computeTangents = value;
}>;
using GetFlip = cppaste::Operation<bool() const, [](const MeshLoadOptions& options) { return options.flipTexCoordV; }>;
using SetFlip = cppaste::Operation<void(bool), [](MeshLoadOptions& options, bool value) {
	options.flipTexCoordV = value;
}>;

namespace
{
	class MeshLoadError : public std::runtime_error
	{
	public:
		using std::runtime_error::runtime_error;
	};

	struct MeshSummary
	{
		std::string name;
		std::uint32_t vertex_count;
		std::size_t index_count;
		bool valid;
		std::array<float, 3> bounds_min;
		std::array<float, 3> bounds_max;
	};

	MeshSummary SummarizeMesh(const synodic::soul::mesh::LoadedMesh& mesh)
	{
		const auto minimum = mesh.bounds.Min();
		const auto maximum = mesh.bounds.Max();
		return {
			mesh.name,
			mesh.data.vertexCount,
			mesh.data.indices.size(),
			mesh.data.IsValid(),
			{minimum.x, minimum.y, minimum.z},
			{maximum.x, maximum.y, maximum.z},
		};
	}

	MeshSummary LoadMesh(const std::filesystem::path& path, MeshLoadOptions options)
	{
		nb::gil_scoped_release release;
		auto result = synodic::soul::gltf::LoadMesh(path, options);
		if (!result)
			throw MeshLoadError(result.error().message());
		return SummarizeMesh(*result);
	}

	using EditorRaster = VulkanRasterBackend<PassthroughSchedulerBackend>;

	struct PreviewOrbit
	{
		float yaw = 0;
		float pitch = 0;

		void Set(float newYaw, float newPitch)
		{
			if (!std::isfinite(newYaw) || !std::isfinite(newPitch))
				throw std::invalid_argument("Viewport orbit must be finite");
			yaw = std::remainder(newYaw, 2 * std::numbers::pi_v<float>);
			pitch = std::clamp(newPitch, -1.3f, 1.3f);
		}
	};

	CommandList BuildPreviewCommands(EditorRaster& raster, synodic::soul::mesh::MeshPreview& preview,
		const std::shared_ptr<const synodic::soul::mesh::LoadedMesh>& asset,
		std::uint32_t width, std::uint32_t height, PreviewOrbit orbit)
	{
		std::shared_ptr<const MeshData> data;
		if (asset)
			data = std::shared_ptr<const MeshData>(asset, &asset->data);
		preview.SetAsset(data);
		auto* allocator = raster.GetFrameAllocator();
		if (!allocator)
			throw std::runtime_error("Soul viewport frame allocator is unavailable");
		allocator->Reset();
		CommandList commands;
		if (asset) {
			auto minimum = asset->bounds.Min();
			auto maximum = asset->bounds.Max();
			auto center = peri::math::Vec3<float>{
				(minimum.x + maximum.x) * 0.5f,
				(minimum.y + maximum.y) * 0.5f,
				(minimum.z + maximum.z) * 0.5f};
			const float radius = std::max({maximum.x - minimum.x, maximum.y - minimum.y,
				maximum.z - minimum.z}) * 0.5f;
			if (!std::isfinite(radius) || radius <= 0 ||
				!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z))
				throw std::runtime_error("Mesh viewport bounds are invalid");
			const float aspect = static_cast<float>(width) / static_cast<float>(height);
			const float distance = radius * 4.0f / std::min(aspect, 1.0f);
			const float nearPlane = radius * 0.01f;
			const float farPlane = distance + radius * 10.0f;
			if (!std::isfinite(farPlane) || nearPlane <= 0 || farPlane <= nearPlane)
				throw std::runtime_error("Mesh viewport scale is unsupported");
			const float elevation = std::clamp(std::atan2(radius * 0.5f, distance) + orbit.pitch, -1.45f, 1.45f);
			const float cameraDistance = std::hypot(distance, radius * 0.5f);
			const float horizontal = cameraDistance * std::cos(elevation);
			auto camera = peri::math::Vec3<float>{
				center.x + horizontal * std::sin(orbit.yaw),
				center.y + cameraDistance * std::sin(elevation),
				center.z + horizontal * std::cos(orbit.yaw)};
			auto identity = peri::math::Mat4<float>{
				1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
			auto view = peri::math::LookAt(camera, center, peri::math::Vec3<float>{0, 1, 0});
			auto projection = peri::math::Perspective(0.785398f, aspect, nearPlane, farPlane);
			synodic::soul::mesh::PreviewParameters parameters{
				projection * view * identity, identity, identity, camera, {1, 0.2f, 0.2f, 1}};
			preview.Record(*allocator, parameters, commands);
		} else {
			DrawMeshTasksCommand noDraw{};
			noDraw.groupCountX = 0;
			noDraw.groupCountY = 1;
			noDraw.groupCountZ = 1;
			commands.DrawMeshTasks(noDraw);
		}
		return commands;
	}

	class EditorViewport final
	{
	public:
		EditorViewport(EditorRaster& raster, std::uintptr_t window,
			std::uint32_t width, std::uint32_t height) :
			raster_(raster), preview_(raster_),
			width_(width), height_(height)
		{
			auto nativeSurface = synodic::soul::vulkan::CreateNativeWindowSurface(raster_.InstanceHandle(), window);
			surface_ = raster_.CreateSurface(nativeSurface, {width, height});
			hasSurface_ = true;
			pass_ = raster_.CreatePass(ShaderSet{}, [](Entity) {});
			raster_.AttachSurface(pass_, surface_);
		}

		~EditorViewport()
		{
			try {
				Close();
			} catch (const std::exception& error) {
				std::cerr << "Soul viewport shutdown failed: " << error.what() << '\n';
			}
		}

		void Resize(std::uint32_t width, std::uint32_t height)
		{
			RequireOpen();
			width_ = width;
			height_ = height;
			raster_.UpdateSurface(surface_, {width, height});
		}

		void Render(std::shared_ptr<const synodic::soul::mesh::LoadedMesh> asset)
		{
			RequireOpen();
			if (width_ == 0 || height_ == 0)
				return;
			raster_.DeviceHandle().waitIdle();
			auto commands = BuildPreviewCommands(raster_, preview_, asset, width_, height_, orbit_);
			raster_.ExecutePass(pass_, surface_, commands);
			raster_.Present();
		}

		void Close()
		{
			if (!hasSurface_)
				return;
			raster_.DeviceHandle().waitIdle();
			preview_.SetAsset({});
			raster_.RemoveSurface(surface_);
			hasSurface_ = false;
		}

		void SetOrbit(float yaw, float pitch) { RequireOpen(); orbit_.Set(yaw, pitch); }

	private:
		void RequireOpen() const
		{
			if (!hasSurface_)
				throw std::logic_error("The Soul viewport is closed");
		}

		EditorRaster& raster_;
		synodic::soul::mesh::MeshPreview preview_;
		Entity surface_;
		Entity pass_;
		std::uint32_t width_;
		std::uint32_t height_;
		PreviewOrbit orbit_;
		bool hasSurface_ = false;
	};

	class EditorTargetViewport final
	{
	public:
		EditorTargetViewport(EditorRaster& raster, Entity pass) :
			raster_(raster), preview_(raster), leases_(std::make_shared<RenderTargetLeases>()),
			pass_(pass)
		{
		}

		~EditorTargetViewport()
		{
			try {
				Close();
			} catch (const std::exception& error) {
				std::cerr << "Soul target viewport shutdown failed: " << error.what() << '\n';
			}
		}

		void Attach(VkImage image, VkImageView view, std::uint32_t width, std::uint32_t height)
		{
			if (target_)
				throw std::logic_error("A viewport target is already attached");
			leases_->Configure({width, height, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1,
				raster_.DeviceIdentity()}, 1);
			auto lease = leases_->Acquire().value();
			try {
				target_ = raster_.CreateTarget(pass_,
					{raster_.DeviceHandle(), vk::Image(image), vk::ImageView(view), {width, height},
						vk::Format::eR8G8B8A8Unorm}, leases_, lease);
			} catch (...) {
				leases_->Cancel(lease);
				leases_->Suspend();
				static_cast<void>(leases_->CollectRetired());
				throw;
			}
			lease_ = lease;
			width_ = width;
			height_ = height;
			initialized_ = false;
		}

		void Record(VkCommandBuffer command, const std::shared_ptr<const synodic::soul::mesh::LoadedMesh>& asset)
		{
			if (!target_ || !lease_)
				throw std::logic_error("The viewport target is not attached");
			if (presented_) {
				leases_->Release(*lease_);
				lease_ = leases_->Acquire().value();
				presented_ = false;
			}
			auto commands = BuildPreviewCommands(raster_, preview_, asset, width_, height_, orbit_);
			raster_.RecordTarget(pass_, *target_, *lease_, vk::CommandBuffer(command),
				initialized_ ? vk::ImageLayout::eShaderReadOnlyOptimal : vk::ImageLayout::eUndefined, commands);
			leases_->Publish(*lease_);
			leases_->Present(*lease_);
			presented_ = true;
			initialized_ = true;
		}

		void Detach()
		{
			if (!target_)
				return;
			raster_.DeviceHandle().waitIdle();
			if (lease_) {
				if (presented_)
					leases_->Release(*lease_);
				else
					leases_->Cancel(*lease_);
				lease_.reset();
				presented_ = false;
			}
			raster_.RemoveTarget(*target_);
			target_.reset();
			leases_->Suspend();
			static_cast<void>(leases_->CollectRetired());
			preview_.SetAsset({});
		}

		void Close()
		{
			Detach();
		}

		void SetOrbit(float yaw, float pitch) { orbit_.Set(yaw, pitch); }

	private:
		EditorRaster& raster_;
		synodic::soul::mesh::MeshPreview preview_;
		std::shared_ptr<RenderTargetLeases> leases_;
		Entity pass_;
		std::optional<VulkanTargetId> target_;
		std::optional<RenderTargetLease> lease_;
		std::uint32_t width_ = 0;
		std::uint32_t height_ = 0;
		PreviewOrbit orbit_;
		bool presented_ = false;
		bool initialized_ = false;
	};

	using EditorEngine = synodic::Soul<
		PassthroughSchedulerBackend, MockBackend, MockInputBackend, std::unique_ptr<EditorRaster>,
		StandardRenderGraphBackend, MockWindowBackend, StandardGUIBackend>;
	using InstrumentationService = honesty::instrumentation::InstrumentationService<
		cppaste::OwnedDirectService<honesty::instrumentation::Backend>>;

	struct MetricValue
	{
		std::string name;
		std::string unit;
		double value;
		std::string outcome;
	};

	struct TelemetrySnapshot
	{
		bool instrumentation_enabled;
		std::vector<std::string> logs;
		std::uint64_t dropped_logs;
		std::vector<MetricValue> metrics;
	};

	class EditorSession final
	{
	public:
		explicit EditorSession(std::size_t logCapacity) :
			sink_(std::make_shared<honesty::log::RingBuffer<std::mutex>>(logCapacity)),
			logs_(std::make_shared<honesty::instrumentation::LogReceiver>(sink_)),
			metrics_(std::make_shared<honesty::instrumentation::MetricReceiver>(logs_, std::vector<double>{})),
			backend_(std::make_shared<honesty::instrumentation::Backend>(metrics_)),
			service_(std::make_shared<InstrumentationService>(cppaste::OwnedDirectService(backend_))),
			writer_(service_),
			logger_(honesty::log::RootLogger().CreateLogger("soul.editor"))
		{
			std::lock_guard lock(ownerMutex_);
			if (active_ || peri::instrumentation::DefaultBackend())
				throw std::logic_error("An application instrumentation session is already active.");
			logger_.SetSink(sink_.get());
			honesty::instrumentation::SharedInstrumentationBinding binding(backend_);
			peri::instrumentation::SetDefault([binding] { return honesty::instrumentation::MakeDefault(binding); });
			try
			{
				engine_ = std::make_unique<EditorEngine>(
					parameters_, MockInputBackend{}, MockWindowBackend{}, std::unique_ptr<EditorRaster>{});
				logger_.Info("Soul editor session started");
			}
			catch (...)
			{
				peri::instrumentation::SetDefault(
					[] { return std::shared_ptr<const peri::instrumentation::NativeHandle>{}; });
				throw;
			}
			active_ = true;
		}

		~EditorSession()
		{
			try
			{
				Close();
			}
			catch (const std::exception& error)
			{
				std::cerr << "Soul editor session shutdown failed: " << error.what() << '\n';
			}
		}

		MeshSummary Load(std::filesystem::path path, MeshLoadOptions options)
		{
			return LoadImpl(std::move(path), options, std::nullopt);
		}

		std::uint64_t BeginMeshLoad()
		{
			std::shared_lock lock(lifetime_);
			RequireOpen();
			return selection_.Begin();
		}

		MeshSummary LoadSelected(std::filesystem::path path, MeshLoadOptions options, std::uint64_t request)
		{
			return LoadImpl(std::move(path), options, request);
		}

		void ClearMesh()
		{
			std::shared_lock lock(lifetime_);
			RequireOpen();
			selection_.Clear();
		}

		std::optional<MeshSummary> SelectedMesh()
		{
			std::shared_lock lock(lifetime_);
			RequireOpen();
			auto selected = selection_.Current();
			if (!selected)
				return std::nullopt;
			return SummarizeMesh(*selected);
		}

		void OpenViewport(std::uintptr_t window, std::filesystem::path shaders,
			std::uint32_t width, std::uint32_t height)
		{
			nb::gil_scoped_release release;
			std::unique_lock lock(lifetime_);
			RequireOpen();
			if (viewport_ || !targetViewports_.empty())
				throw std::logic_error("A Soul viewport is already open");
			auto& raster = engine_->Raster();
			raster = std::make_unique<EditorRaster>(engine_->Scheduler(), std::move(shaders));
			try {
				viewport_ = std::make_unique<EditorViewport>(*raster, window, width, height);
			} catch (...) {
				raster.reset();
				throw;
			}
		}

		void ResizeViewport(std::uint32_t width, std::uint32_t height)
		{
			nb::gil_scoped_release release;
			std::shared_lock lock(lifetime_);
			RequireOpen();
			std::lock_guard viewportLock(viewportMutex_);
			RequireViewport().Resize(width, height);
		}

		void RenderViewport()
		{
			nb::gil_scoped_release release;
			std::shared_lock lock(lifetime_);
			RequireOpen();
			std::lock_guard viewportLock(viewportMutex_);
			RequireViewport().Render(selection_.Current());
		}

		void SetViewportOrbit(float yaw, float pitch)
		{
			nb::gil_scoped_release release;
			std::shared_lock lock(lifetime_);
			RequireOpen();
			std::lock_guard viewportLock(viewportMutex_);
			RequireViewport().SetOrbit(yaw, pitch);
		}

		void CloseViewport()
		{
			nb::gil_scoped_release release;
			std::unique_lock lock(lifetime_);
			RequireOpen();
			if (viewport_) {
				viewport_->Close();
				viewport_.reset();
				engine_->Raster().reset();
			}
		}

		nb::capsule EditorBridge()
		{
			std::shared_lock lock(lifetime_);
			RequireOpen();
			return nb::capsule(&bridge_, SOUL_EDITOR_BRIDGE_CAPSULE);
		}

	private:
		template<typename Function>
		static int BridgeCall(char* error, std::size_t capacity, Function&& function) noexcept
		{
			try {
				function();
				return 1;
			} catch (const std::exception& exception) {
				if (error && capacity)
					std::snprintf(error, capacity, "%s", exception.what());
			} catch (...) {
				if (error && capacity)
					std::snprintf(error, capacity, "%s", "Unknown Soul viewport error");
			}
			return 0;
		}

		static int BridgeOpen(void* context, const char* shaders, std::uint64_t* id, SoulEditorVulkanDevice* result,
			char* error, std::size_t capacity) noexcept
		{
			return BridgeCall(error, capacity, [&] {
				if (!context || !shaders || !id || !result)
					throw std::invalid_argument("Invalid viewport bridge arguments");
				auto& session = *static_cast<EditorSession*>(context);
				std::unique_lock lock(session.lifetime_);
				session.RequireOpen();
				if (session.viewport_)
					throw std::logic_error("A native Soul viewport is already open");
				if (session.nextTargetId_ == std::numeric_limits<std::uint64_t>::max())
					throw std::overflow_error("Soul viewport identifiers exhausted");
				auto& raster = session.engine_->Raster();
				const bool createRaster = !raster;
				const auto shaderPath = std::filesystem::path(
					reinterpret_cast<const char8_t*>(shaders)).lexically_normal();
				if (!createRaster && shaderPath != session.targetShaders_)
					throw std::invalid_argument("Soul target viewports must use the same shader directory");
				if (createRaster)
					raster = std::make_unique<EditorRaster>(session.engine_->Scheduler(), shaderPath);
				try {
					const auto family = raster->GraphicsQueueFamily();
					const SoulEditorVulkanDevice handles = {
						reinterpret_cast<VkInstance>(raster->InstanceHandle()),
						static_cast<VkPhysicalDevice>(raster->PhysicalDeviceHandle()),
						static_cast<VkDevice>(raster->DeviceHandle()),
						static_cast<VkQueue>(raster->DeviceHandle().getQueue(family, 0)), family};
					if (createRaster) {
						session.targetShaders_ = shaderPath;
						session.targetPass_ = raster->CreateTargetPass(
							ShaderSet{}, [](Entity) {}, vk::Format::eR8G8B8A8Unorm);
					}
					auto viewport = std::make_unique<EditorTargetViewport>(*raster, *session.targetPass_);
					const auto nextId = ++session.nextTargetId_;
					session.targetViewports_.emplace(nextId, std::move(viewport));
					*id = nextId;
					*result = handles;
				} catch (...) {
					if (createRaster) {
						raster.reset();
						session.targetShaders_.clear();
						session.targetPass_.reset();
					}
					throw;
				}
			});
		}

		static int BridgeAttach(void* context, std::uint64_t id, VkImage image, VkImageView view, std::uint32_t width,
			std::uint32_t height, char* error, std::size_t capacity) noexcept
		{
			return BridgeCall(error, capacity, [&] {
				if (!context)
					throw std::invalid_argument("Invalid viewport bridge context");
				auto& session = *static_cast<EditorSession*>(context);
				std::shared_lock lock(session.lifetime_);
				session.RequireOpen();
				std::lock_guard viewportLock(session.viewportMutex_);
				session.RequireTargetViewport(id).Attach(image, view, width, height);
			});
		}

		static int BridgeRecord(void* context, std::uint64_t id, VkCommandBuffer command,
			char* error, std::size_t capacity) noexcept
		{
			return BridgeCall(error, capacity, [&] {
				if (!context || !command)
					throw std::invalid_argument("Invalid viewport bridge command");
				auto& session = *static_cast<EditorSession*>(context);
				std::shared_lock lock(session.lifetime_);
				session.RequireOpen();
				std::lock_guard viewportLock(session.viewportMutex_);
				session.RequireTargetViewport(id).Record(command, session.selection_.Current());
			});
		}

		static int BridgeDetach(void* context, std::uint64_t id, char* error, std::size_t capacity) noexcept
		{
			return BridgeCall(error, capacity, [&] {
				if (!context)
					throw std::invalid_argument("Invalid viewport bridge context");
				auto& session = *static_cast<EditorSession*>(context);
				std::shared_lock lock(session.lifetime_);
				session.RequireOpen();
				std::lock_guard viewportLock(session.viewportMutex_);
				session.RequireTargetViewport(id).Detach();
			});
		}

		static int BridgeSetOrbit(void* context, std::uint64_t id, float yaw, float pitch,
			char* error, std::size_t capacity) noexcept
		{
			return BridgeCall(error, capacity, [&] {
				if (!context)
					throw std::invalid_argument("Invalid viewport bridge context");
				auto& session = *static_cast<EditorSession*>(context);
				std::shared_lock lock(session.lifetime_);
				session.RequireOpen();
				std::lock_guard viewportLock(session.viewportMutex_);
				session.RequireTargetViewport(id).SetOrbit(yaw, pitch);
			});
		}

		static int BridgeClose(void* context, std::uint64_t id, char* error, std::size_t capacity) noexcept
		{
			return BridgeCall(error, capacity, [&] {
				if (!context)
					throw std::invalid_argument("Invalid viewport bridge context");
				auto& session = *static_cast<EditorSession*>(context);
				std::unique_lock lock(session.lifetime_);
				session.RequireOpen();
				auto viewport = session.targetViewports_.find(id);
				if (viewport == session.targetViewports_.end())
					throw std::logic_error("The Soul target viewport is not open");
				viewport->second->Close();
				session.targetViewports_.erase(viewport);
				if (session.targetViewports_.empty()) {
					session.engine_->Raster().reset();
					session.targetShaders_.clear();
					session.targetPass_.reset();
				}
			});
		}

		MeshSummary LoadImpl(std::filesystem::path path, MeshLoadOptions options,
			std::optional<std::uint64_t> request)
		{
			nb::gil_scoped_release release;
			std::shared_lock lock(lifetime_);
			RequireOpen();
			auto scope = writer_.Scope([] {
				return peri::instrumentation::Event{.name = "soul.editor.asset.load"};
			});
			auto result = synodic::soul::gltf::LoadMesh(path, options);
			const bool success = result.has_value();
			writer_.Counter([&] {
				return peri::instrumentation::Event{
					.name = "soul.editor.asset.loads", .value = 1, .unit = "count",
					.attributes = {{"outcome", std::string(success ? "success" : "failure")}},
					.parent_scope = scope.Token()};
			});
			writer_.Log([&] {
				return peri::instrumentation::Event{
					.name = "soul.editor.asset.load",
					.level = success ? peri::instrumentation::Level::info : peri::instrumentation::Level::error,
					.message = success ? "Asset loaded" : result.error().message(),
					.parent_scope = scope.Token()};
			});
			if (!result)
				throw MeshLoadError(result.error().message());
			auto summary = SummarizeMesh(*result);
			if (request)
				static_cast<void>(selection_.Complete(*request, std::move(*result)));
			return summary;
		}

	public:
		TelemetrySnapshot Snapshot()
		{
			std::shared_lock lock(lifetime_);
			RequireOpen();
			auto captured = sink_->Snapshot();
			auto counters = metrics_->Snapshot();
			TelemetrySnapshot result{peri::instrumentation::enabled, {}, captured.dropped, {}};
			for (auto& record : captured.records)
				result.logs.push_back(std::move(record.message));
			for (const auto& metric : counters.series)
			{
				std::string outcome;
				for (const auto& attribute : metric.attributes)
					if (attribute.name == "outcome")
						if (const auto* value = std::get_if<std::string>(&attribute.value))
							outcome = *value;
				result.metrics.push_back({metric.name, metric.unit, metric.value, std::move(outcome)});
			}
			return result;
		}

		void Close()
		{
			std::unique_lock lock(lifetime_);
			if (closed_)
				return;
			if (!targetViewports_.empty())
				throw std::logic_error("Close the target viewports before closing the session.");
			if (viewport_) {
				viewport_->Close();
				viewport_.reset();
			}
			selection_.Clear();
			engine_.reset();
			peri::instrumentation::SetDefault(
				[] { return std::shared_ptr<const peri::instrumentation::NativeHandle>{}; });
			logger_.Info("Soul editor session stopped");
			service_->Flush();
			service_->Shutdown();
			closed_ = true;
			std::lock_guard ownerLock(ownerMutex_);
			active_ = false;
		}

	private:
		void RequireOpen() const
		{
			if (closed_)
				throw std::logic_error("The Soul editor session is closed.");
		}

		EditorViewport& RequireViewport() const
		{
			if (!viewport_)
				throw std::logic_error("The Soul viewport is not open.");
			return *viewport_;
		}

		EditorTargetViewport& RequireTargetViewport(std::uint64_t id) const
		{
			const auto viewport = targetViewports_.find(id);
			if (viewport == targetViewports_.end())
				throw std::logic_error("The Soul target viewport is not open.");
			return *viewport->second;
		}

		inline static std::mutex ownerMutex_;
		inline static bool active_ = false;
		std::shared_mutex lifetime_;
		std::mutex viewportMutex_;
		bool closed_ = false;
		synodic::soul::mesh::MeshSelection selection_;
		synodic::soul::Parameters parameters_;
		std::shared_ptr<honesty::log::RingBuffer<std::mutex>> sink_;
		std::shared_ptr<honesty::instrumentation::LogReceiver> logs_;
		std::shared_ptr<honesty::instrumentation::MetricReceiver> metrics_;
		std::shared_ptr<honesty::instrumentation::Backend> backend_;
		std::shared_ptr<InstrumentationService> service_;
		peri::instrumentation::Writer<InstrumentationService> writer_;
		honesty::log::Logger logger_;
		std::unique_ptr<EditorEngine> engine_;
		std::unique_ptr<EditorViewport> viewport_;
		std::unordered_map<std::uint64_t, std::unique_ptr<EditorTargetViewport>> targetViewports_;
		std::uint64_t nextTargetId_ = 0;
		std::filesystem::path targetShaders_;
		std::optional<Entity> targetPass_;
		SoulEditorBridge bridge_{SOUL_EDITOR_BRIDGE_VERSION, this, &BridgeOpen, &BridgeAttach,
			&BridgeRecord, &BridgeSetOrbit, &BridgeDetach, &BridgeClose};
	};
}

NB_MODULE(_native, module)
{
	nb::exception<MeshLoadError>(module, "MeshLoadError");
	nb::class_<MeshSummary>(module, "MeshSummary")
		.def_ro("name", &MeshSummary::name)
		.def_ro("vertex_count", &MeshSummary::vertex_count)
		.def_ro("index_count", &MeshSummary::index_count)
		.def_ro("valid", &MeshSummary::valid)
		.def_ro("bounds_min", &MeshSummary::bounds_min)
		.def_ro("bounds_max", &MeshSummary::bounds_max);
	auto options = nb::class_<MeshLoadOptions>(module, "MeshLoadOptions");
	options.def(nb::init<>());
	options.def(nb::init<const MeshLoadOptions&>(), nb::arg("other"));
	cppaste::binding::nanobind::def_property(options, cppaste::Property<GetScale, SetScale>("scale"));
	cppaste::binding::nanobind::def_property(options, cppaste::Property<GetNormals, SetNormals>("generate_normals"));
	cppaste::binding::nanobind::def_property(options, cppaste::Property<GetTangents, SetTangents>("compute_tangents"));
	cppaste::binding::nanobind::def_property(options, cppaste::Property<GetFlip, SetFlip>("flip_tex_coord_v"));
	nb::class_<MetricValue>(module, "MetricValue")
		.def_ro("name", &MetricValue::name)
		.def_ro("unit", &MetricValue::unit)
		.def_ro("value", &MetricValue::value)
		.def_ro("outcome", &MetricValue::outcome);
	nb::class_<TelemetrySnapshot>(module, "TelemetrySnapshot")
		.def_ro("instrumentation_enabled", &TelemetrySnapshot::instrumentation_enabled)
		.def_ro("logs", &TelemetrySnapshot::logs)
		.def_ro("dropped_logs", &TelemetrySnapshot::dropped_logs)
		.def_ro("metrics", &TelemetrySnapshot::metrics);
	auto session = nb::class_<EditorSession>(module, "EditorSession");
	session.def(nb::init<std::size_t>(), nb::arg("log_capacity") = 256);
	session.def("_editor_bridge", &EditorSession::EditorBridge);
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::Load>>(
		session, "load_mesh", nb::arg("path"), nb::arg("options"));
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::BeginMeshLoad>>(
		session, "begin_mesh_load");
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::LoadSelected>>(
		session, "load_selected_mesh", nb::arg("path"), nb::arg("options"), nb::arg("request"));
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::ClearMesh>>(session, "clear_mesh");
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::SelectedMesh>>(session, "selected_mesh");
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::OpenViewport>>(
		session, "open_viewport", nb::arg("window"), nb::arg("shaders"), nb::arg("width"), nb::arg("height"));
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::ResizeViewport>>(
		session, "resize_viewport", nb::arg("width"), nb::arg("height"));
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::RenderViewport>>(session, "render_viewport");
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::SetViewportOrbit>>(
		session, "set_viewport_orbit", nb::arg("yaw"), nb::arg("pitch"));
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::CloseViewport>>(session, "close_viewport");
	cppaste::binding::nanobind::def<cppaste::MemberOperation<&EditorSession::Snapshot>>(session, "snapshot");
	session.def("close", [](EditorSession& value) {
		nb::gil_scoped_release release;
		value.Close();
	});
	module.def("load_mesh", [](const std::filesystem::path& path) {
		return LoadMesh(path, {});
	}, nb::arg("path"));
	module.def("load_mesh", &LoadMesh, nb::arg("path"), nb::arg("options"));

	auto mesh = nb::class_<MeshData>(module, "MeshData");
	mesh.def(nb::init<>());
	mesh.def_ro("vertex_count", &MeshData::vertexCount);
	cppaste::binding::nanobind::def<Resize>(mesh, "resize", nb::arg("count"));
	cppaste::binding::nanobind::def<IsValid>(mesh, "is_valid");
	cppaste::binding::nanobind::def<VertexBufferSize>(mesh, "vertex_buffer_size");
}
