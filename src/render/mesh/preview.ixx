export module synodic.soul.render.mesh:preview;

import std;
import synodic.periapsis;
import synodic.soul.raster;
import :meshlet;
import :upload;

export namespace synodic::soul::mesh
{
	struct PreviewParameters
	{
		peri::math::Mat4<float> mvp;
		peri::math::Mat4<float> model;
		peri::math::Mat4<float> normalMatrix;
		peri::math::Vec3<float> cameraPosition;
		peri::math::Vec4<float> baseColor;
	};

	namespace detail
	{
		struct PreviewInstance
		{
			peri::math::Mat4<float> mvp, model, normalMatrix;
		};
		struct PreviewMaterial
		{
			peri::math::Vec4<float> baseColor;
			float metallic, roughness, ao, padding;
			peri::math::Vec4<float> emissive;
		};
		struct PreviewLight
		{
			float positionX, positionY, positionZ, range;
			float directionX, directionY, directionZ, spotAngle;
			float colorR, colorG, colorB, intensity;
			std::uint32_t type, castShadows;
			float padding[2];
		};
		struct PreviewLighting
		{
			float cameraX, cameraY, cameraZ;
			std::uint32_t lightCount;
			float ambientR, ambientG, ambientB, ambientIntensity;
			PreviewLight lights[4];
		};
		struct PreviewMesh
		{
			GPUDeviceAddress vertices, meshletVertices, meshletTriangles, meshlets, bounds, instance;
			std::uint32_t meshletCount, padding;
		};
		struct PreviewPixel
		{
			GPUDeviceAddress material, scene;
			std::uint32_t baseColorTexture, normalTexture, metallicRoughnessTexture;
			std::uint32_t aoTexture, emissiveTexture, sampler, padding[2];
		};

		static_assert(sizeof(PreviewInstance) == 192);
		static_assert(sizeof(PreviewMaterial) == 48);
		static_assert(sizeof(PreviewLight) == 64);
		static_assert(sizeof(PreviewLighting) == 288);
		static_assert(sizeof(PreviewMesh) == 56);
		static_assert(sizeof(PreviewPixel) == 48);
	}

	inline void RecordPreview(FrameAllocator& allocator, const GPUMeshletMesh& mesh,
		const PreviewParameters& parameters, CommandList& commands)
	{
		if (!mesh.IsValid() || mesh.vertexIndexBuffer == 0 || mesh.primitiveIndexBuffer == 0 ||
			mesh.vertexBufferGPU == InvalidGPUAddress || mesh.vertexIndexBufferGPU == InvalidGPUAddress ||
			mesh.primitiveIndexBufferGPU == InvalidGPUAddress || mesh.meshletBufferGPU == InvalidGPUAddress) {
			throw std::invalid_argument("Cannot preview an invalid mesh");
		}
		auto instance = allocator.AllocateTyped<detail::PreviewInstance>();
		auto material = allocator.AllocateTyped<detail::PreviewMaterial>();
		auto lighting = allocator.AllocateTyped<detail::PreviewLighting>();
		auto meshData = allocator.AllocateTyped<detail::PreviewMesh>();
		auto pixelData = allocator.AllocateTyped<detail::PreviewPixel>();
		if (!instance.IsValid() || !material.IsValid() || !lighting.IsValid() ||
			!meshData.IsValid() || !pixelData.IsValid()) {
			throw std::runtime_error("Unable to allocate mesh preview frame data");
		}

		*instance.As<detail::PreviewInstance>() = {parameters.mvp, parameters.model, parameters.normalMatrix};
		*material.As<detail::PreviewMaterial>() = {parameters.baseColor, 0, 0.5f, 1, 0, {0, 0, 0, 0}};
		*lighting.As<detail::PreviewLighting>() = {
			parameters.cameraPosition.x, parameters.cameraPosition.y, parameters.cameraPosition.z,
			0, 0.2f, 0.2f, 0.2f, 1, {}};
		*meshData.As<detail::PreviewMesh>() = {
			mesh.vertexBufferGPU, mesh.vertexIndexBufferGPU, mesh.primitiveIndexBufferGPU,
			mesh.meshletBufferGPU, mesh.boundsBufferGPU, instance.gpu, mesh.meshletCount, 0};
		constexpr auto noTexture = std::numeric_limits<std::uint32_t>::max();
		*pixelData.As<detail::PreviewPixel>() = {
			material.gpu, lighting.gpu, noTexture, noTexture, noTexture, noTexture, noTexture, 0, {0, 0}};

		DrawMeshTasksCommand draw{};
		draw.meshData = meshData.gpu;
		draw.pixelData = pixelData.gpu;
		draw.groupCountX = mesh.meshletCount;
		draw.groupCountY = 1;
		draw.groupCountZ = 1;
		commands.DrawMeshTasks(draw);
	}

	class MeshPreview
	{
	public:
		explicit MeshPreview(RasterModule& raster) : uploader_(raster) {}

		~MeshPreview()
		{
			if (mesh_.IsValid())
				uploader_.DestroyMeshletMesh(mesh_);
		}

		MeshPreview(const MeshPreview&) = delete;
		MeshPreview& operator=(const MeshPreview&) = delete;
		MeshPreview(MeshPreview&&) = delete;
		MeshPreview& operator=(MeshPreview&&) = delete;

		void SetAsset(std::shared_ptr<const MeshData> asset)
		{
			if (asset == asset_)
				return;
			GPUMeshletMesh replacement;
			if (asset)
			{
				replacement = uploader_.UploadMeshletMesh(*asset);
				if (!replacement.IsValid())
					throw std::runtime_error("Unable to upload mesh preview");
			}
			if (mesh_.IsValid())
				uploader_.DestroyMeshletMesh(mesh_);
			mesh_ = std::move(replacement);
			asset_ = std::move(asset);
		}

		void Record(FrameAllocator& allocator, const PreviewParameters& parameters, CommandList& commands) const
		{
			RecordPreview(allocator, mesh_, parameters, commands);
		}

	private:
		MeshUploader uploader_;
		std::shared_ptr<const MeshData> asset_;
		GPUMeshletMesh mesh_;
	};
}
