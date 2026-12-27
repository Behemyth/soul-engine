module;
#include <glaze/glaze.hpp>

export module synodic.soul.transput:gltf_loader;

import std;
import synodic.soul.render.mesh;
import :mesh_error;
import :mesh_loader;
import :gltf_types;

export namespace synodic::soul::gltf
{
	// PBR vertex layout offsets (in floats, not bytes)
	// Layout: position(3) + normal(3) + tangent(4) + texcoord(2) = 12 floats = 48 bytes
	constexpr std::size_t PBR_POSITION_OFFSET = 0;   // floats 0-2
	constexpr std::size_t PBR_NORMAL_OFFSET = 3;     // floats 3-5
	constexpr std::size_t PBR_TANGENT_OFFSET = 6;    // floats 6-9
	constexpr std::size_t PBR_TEXCOORD_OFFSET = 10;  // floats 10-11
	constexpr std::size_t PBR_FLOATS_PER_VERTEX = 12;

	// GLTF Mesh Loader Backend
	// Supports both .gltf (JSON + external/embedded buffers) and .glb (binary container)
	//
	// Coordinate System:
	// glTF uses a right-handed coordinate system with +Y up, matching Soul Engine.
	// No coordinate transformation is applied during import.
	//
	// Current Limitations (Future improvements):
	// - Only loads the first mesh and first primitive
	// - Does not load material textures
	// - Does not support morph targets or skinning
	// - Does not process scene hierarchy/transforms
	// - External .bin files not yet supported (use GLB or embedded base64)

	class GLTFLoader : public mesh::MeshLoader
	{
	public:
		GLTFLoader()           = default;
		~GLTFLoader() override = default;

		[[nodiscard]] bool SupportsExtension(std::string_view extension) const override
		{
			return extension == ".gltf" || extension == ".glb" ||
			       extension == "gltf" || extension == "glb";
		}

		[[nodiscard]] mesh::MeshResult<mesh::LoadedMesh> Load(
			const std::filesystem::path& path,
			const mesh::MeshLoadOptions& options = {}) override
		{
			// Read file into memory
			std::ifstream file(path, std::ios::binary | std::ios::ate);
			if (!file)
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::FileNotFound));
			}

			const auto fileSize = file.tellg();
			if (fileSize < 0)
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::FileReadError));
			}
			file.seekg(0, std::ios::beg);

			std::vector<std::byte> fileData(static_cast<std::size_t>(fileSize));
			if (!file.read(reinterpret_cast<char*>(fileData.data()), fileSize))
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::FileReadError));
			}

			auto result = LoadFromMemory(fileData, path.extension().string(), options);
			if (result)
			{
				result->sourcePath = path;
			}
			return result;
		}

		[[nodiscard]] mesh::MeshResult<mesh::LoadedMesh> LoadFromMemory(
			std::span<const std::byte> data,
			[[maybe_unused]] std::string_view hint,
			const mesh::MeshLoadOptions& options = {}) override
		{
			if (data.size() < 4)
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidFormat));
			}

			// Check for GLB magic number
			std::uint32_t magic;
			std::memcpy(&magic, data.data(), sizeof(magic));
			if (magic == GLBMagic)
			{
				return LoadGLB(data, options);
			}

			// Assume JSON (.gltf)
			return LoadGLTFJson(data, {}, options);
		}

	private:
		// Load GLB binary container format
		[[nodiscard]] mesh::MeshResult<mesh::LoadedMesh> LoadGLB(
			std::span<const std::byte> data,
			const mesh::MeshLoadOptions& options)
		{
			if (data.size() < sizeof(GLBHeader))
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidGLBHeader));
			}

			// Parse header
			GLBHeader header;
			std::memcpy(&header, data.data(), sizeof(header));
			if (header.magic != GLBMagic)
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidGLBHeader));
			}
			if (header.version != GLBVersion)
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::UnsupportedVersion));
			}
			if (header.length < sizeof(GLBHeader) || header.length > data.size())
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidGLBHeader));
			}

			// Parse chunks
			std::span<const std::byte> jsonChunk;
			std::span<const std::byte> binChunk;

			std::size_t offset = sizeof(GLBHeader);
			while (offset <= header.length && header.length - offset >= sizeof(GLBChunkHeader))
			{
				GLBChunkHeader chunkHeader;
				std::memcpy(&chunkHeader, data.data() + offset, sizeof(chunkHeader));
				offset += sizeof(GLBChunkHeader);

				if (chunkHeader.chunkLength > header.length - offset)
				{
					return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidGLBChunk));
				}

				const auto chunkData = data.subspan(offset, chunkHeader.chunkLength);

				if (chunkHeader.chunkType == ChunkTypeJSON)
				{
					jsonChunk = chunkData;
				}
				else if (chunkHeader.chunkType == ChunkTypeBIN)
				{
					binChunk = chunkData;
				}

				offset += chunkHeader.chunkLength;
			}

			if (offset != header.length)
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidGLBChunk));
			}

			if (jsonChunk.empty())
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::MissingJsonChunk));
			}

			return LoadGLTFJson(jsonChunk, binChunk, options);
		}

		// Load GLTF JSON format (with optional embedded binary data)
		[[nodiscard]] mesh::MeshResult<mesh::LoadedMesh> LoadGLTFJson(
			std::span<const std::byte> jsonData,
			std::span<const std::byte> binaryData,
			const mesh::MeshLoadOptions& options)
		{
			// Parse JSON
			std::string_view jsonStr(reinterpret_cast<const char*>(jsonData.data()), jsonData.size());

			Document doc;
			const auto parseError = glz::read_json(doc, jsonStr);
			if (parseError)
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidJson));
			}

			// Validate glTF version
			if (doc.asset.version.empty() || doc.asset.version[0] != '2')
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::UnsupportedVersion));
			}

			// Get buffer data (either from GLB binary chunk or embedded base64)
			std::vector<std::vector<std::byte>> bufferData;
			if (auto result = LoadBuffers(doc, binaryData); result)
			{
				bufferData = std::move(*result);
			}
			else
			{
				return std::unexpected(result.error());
			}

			// Find first mesh
			if (!doc.meshes || doc.meshes->empty())
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::EmptyMesh));
			}

			const auto& gltfMesh = (*doc.meshes)[0];
			if (gltfMesh.primitives.empty())
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::EmptyMesh));
			}

			// Load first primitive (future: support multiple primitives as submeshes)
			const auto& primitive = gltfMesh.primitives[0];
			if (primitive.mode != PrimitiveMode::Triangles)
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::UnsupportedPrimitiveMode));
			}

			return LoadPrimitive(doc, primitive, bufferData, options, gltfMesh.name.value_or(""));
		}

		// Load buffer data from GLB binary chunk or embedded base64 URIs
		[[nodiscard]] mesh::MeshResult<std::vector<std::vector<std::byte>>> LoadBuffers(
			const Document& doc,
			std::span<const std::byte> glbBinaryChunk)
		{
			std::vector<std::vector<std::byte>> buffers;

			if (!doc.buffers)
			{
				return buffers;
			}

			for (std::size_t i = 0; i < doc.buffers->size(); ++i)
			{
				const auto& buffer = (*doc.buffers)[i];

				if (!buffer.uri)
				{
					// No URI - use GLB binary chunk (buffer 0)
					if (i == 0 && !glbBinaryChunk.empty())
					{
						buffers.emplace_back(glbBinaryChunk.begin(), glbBinaryChunk.end());
					}
					else
					{
						return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::MissingBinaryChunk));
					}
				}
				else if (buffer.uri->starts_with("data:"))
				{
					// Base64 embedded data
					auto decoded = DecodeBase64DataUri(*buffer.uri);
					if (!decoded)
					{
						return std::unexpected(decoded.error());
					}
					buffers.push_back(std::move(*decoded));
				}
				else
				{
					// External file - not yet supported
					// Future: Load external .bin files relative to .gltf path
					return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidFormat));
				}
			}

			return buffers;
		}

		// Decode base64 data URI
		[[nodiscard]] mesh::MeshResult<std::vector<std::byte>> DecodeBase64DataUri(std::string_view uri)
		{
			// Format: data:[<mediatype>][;base64],<data>
			const auto commaPos = uri.find(',');
			if (commaPos == std::string_view::npos)
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidFormat));
			}

			const auto base64Data = uri.substr(commaPos + 1);
			return DecodeBase64(base64Data);
		}

		// Simple base64 decoder
		[[nodiscard]] mesh::MeshResult<std::vector<std::byte>> DecodeBase64(std::string_view encoded)
		{
			static constexpr std::array<std::int8_t, 256> decodeTable = []()
			{
				std::array<std::int8_t, 256> table{};
				std::fill(table.begin(), table.end(), -1);
				for (std::size_t i = 0; i < 26; ++i)
				{
					table['A' + i] = static_cast<std::int8_t>(i);
					table['a' + i] = static_cast<std::int8_t>(i + 26);
				}
				for (std::size_t i = 0; i < 10; ++i)
				{
					table['0' + i] = static_cast<std::int8_t>(i + 52);
				}
				table['+'] = 62;
				table['/'] = 63;
				table['='] = 0;  // Padding
				return table;
			}();

			std::vector<std::byte> decoded;
			decoded.reserve((encoded.size() * 3) / 4);

			std::uint32_t buffer = 0;
			std::size_t bits     = 0;

			for (char c : encoded)
			{
				if (c == '=' || std::isspace(static_cast<unsigned char>(c)))
				{
					continue;
				}

				const auto value = decodeTable[static_cast<unsigned char>(c)];
				if (value < 0)
				{
					return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidFormat));
				}

				buffer = (buffer << 6) | static_cast<std::uint32_t>(value);
				bits += 6;

				if (bits >= 8)
				{
					bits -= 8;
					decoded.push_back(static_cast<std::byte>((buffer >> bits) & 0xFF));
				}
			}

			return decoded;
		}

		// Load a single primitive into MeshData with raw float storage
		[[nodiscard]] mesh::MeshResult<mesh::LoadedMesh> LoadPrimitive(
			const Document& doc,
			const Primitive& primitive,
			const std::vector<std::vector<std::byte>>& bufferData,
			const mesh::MeshLoadOptions& options,
			const std::string& meshName)
		{
			mesh::LoadedMesh result;
			result.name = meshName;

			// Get required POSITION attribute
			auto posIt = primitive.attributes.find("POSITION");
			if (posIt == primitive.attributes.end())
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::MissingAttribute));
			}

			const std::size_t posAccessorIndex = posIt->second;
			if (!doc.accessors || posAccessorIndex >= doc.accessors->size())
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidAccessor));
			}

			const auto& posAccessor = (*doc.accessors)[posAccessorIndex];
			const std::size_t vertexCount = posAccessor.count;
			if (vertexCount == 0 || vertexCount > std::numeric_limits<std::uint32_t>::max())
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidVertexData));
			}
			if (auto error = ValidateFloatAttribute(doc, bufferData, posAccessorIndex, 3, vertexCount))
			{
				return std::unexpected(*error);
			}

			// Set up PBR layout and allocate interleaved vertex buffer
			result.data.layout = PBRVertexLayout();
			result.data.Resize(vertexCount);

			// Read positions (vec3 = 3 floats, 12 bytes in glTF)
			if (auto err = ReadFloatAttribute(doc, bufferData, posAccessorIndex, 3,
					result.data.vertexData, PBR_POSITION_OFFSET, PBR_FLOATS_PER_VERTEX, options.scale))
			{
				return std::unexpected(*err);
			}

			// Read normals (optional)
			bool hasNormals = false;
			if (auto normIt = primitive.attributes.find("NORMAL"); normIt != primitive.attributes.end())
			{
				if (auto err = ReadFloatAttribute(doc, bufferData, normIt->second, 3,
						result.data.vertexData, PBR_NORMAL_OFFSET, PBR_FLOATS_PER_VERTEX, 1.0f))
				{
					return std::unexpected(*err);
				}
				hasNormals = true;
			}

			// Read tangents (optional, vec4)
			bool hasTangents = false;
			if (auto tanIt = primitive.attributes.find("TANGENT"); tanIt != primitive.attributes.end())
			{
				if (auto err = ReadFloatAttribute(doc, bufferData, tanIt->second, 4,
						result.data.vertexData, PBR_TANGENT_OFFSET, PBR_FLOATS_PER_VERTEX, 1.0f))
				{
					return std::unexpected(*err);
				}
				hasTangents = true;
			}
			else
			{
				// Initialize tangent w component to 1.0 (handedness)
				for (std::size_t i = 0; i < vertexCount; ++i)
				{
					result.data.vertexData[i * PBR_FLOATS_PER_VERTEX + PBR_TANGENT_OFFSET + 3] = 1.0f;
				}
			}

			// Read texture coordinates (optional, vec2)
			if (auto uvIt = primitive.attributes.find("TEXCOORD_0"); uvIt != primitive.attributes.end())
			{
				if (auto err = ReadFloatAttribute(doc, bufferData, uvIt->second, 2,
						result.data.vertexData, PBR_TEXCOORD_OFFSET, PBR_FLOATS_PER_VERTEX, 1.0f))
				{
					return std::unexpected(*err);
				}

				// Flip V coordinate if requested
				if (options.flipTexCoordV)
				{
					for (std::size_t i = 0; i < vertexCount; ++i)
					{
						float& v = result.data.vertexData[i * PBR_FLOATS_PER_VERTEX + PBR_TEXCOORD_OFFSET + 1];
						v = 1.0f - v;
					}
				}
			}

			// Read indices (optional - if not present, use sequential indices)
			if (primitive.indices)
			{
				if (auto err = ReadIndices(doc, bufferData, *primitive.indices, result.data.indices))
				{
					return std::unexpected(*err);
				}
			}
			else
			{
				// Generate sequential indices
				result.data.indices.resize(vertexCount);
				for (std::size_t i = 0; i < vertexCount; ++i)
				{
					result.data.indices[i] = static_cast<Index>(i);
				}
			}

			if (result.data.indices.size() % 3 != 0 ||
				std::ranges::any_of(result.data.indices, [vertexCount](Index index) { return index >= vertexCount; }))
			{
				return std::unexpected(mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidIndexData));
			}

			// Generate normals if missing and requested
			if (!hasNormals && options.generateNormals)
			{
				GenerateFlatNormals(result.data);
			}

			// Compute tangents if missing and requested
			if (!hasTangents && options.computeTangents)
			{
				result.data.ComputeTangents();
			}

			// Convert glTF's counterclockwise faces to the renderer's clockwise convention.
			for (std::size_t i = 0; i < result.data.indices.size(); i += 3)
			{
				std::swap(result.data.indices[i + 1], result.data.indices[i + 2]);
			}

			// Compute bounds
			result.bounds = ComputeAABB(result.data);

			return result;
		}

		[[nodiscard]] std::optional<std::error_code> ValidateRange(
			const Document& doc,
			const std::vector<std::vector<std::byte>>& bufferData,
			const Accessor& accessor,
			std::size_t elementSize,
			std::size_t stride) const
		{
			if (!doc.bufferViews || accessor.bufferView >= doc.bufferViews->size())
				return mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidBufferView);
			const auto& view = (*doc.bufferViews)[accessor.bufferView];
			if (view.buffer >= bufferData.size())
				return mesh::MakeErrorCode(mesh::MeshErrorCode::OutOfBounds);
			const auto& buffer = bufferData[view.buffer];
			if (view.byteOffset > buffer.size() || view.byteLength > buffer.size() - view.byteOffset ||
				accessor.byteOffset > view.byteLength || stride < elementSize)
				return mesh::MakeErrorCode(mesh::MeshErrorCode::OutOfBounds);
			const auto available = view.byteLength - accessor.byteOffset;
			if (accessor.count && (elementSize > available || accessor.count - 1 > (available - elementSize) / stride))
				return mesh::MakeErrorCode(mesh::MeshErrorCode::OutOfBounds);
			return std::nullopt;
		}

		[[nodiscard]] std::optional<std::error_code> ValidateFloatAttribute(
			const Document& doc,
			const std::vector<std::vector<std::byte>>& bufferData,
			std::size_t accessorIndex,
			std::size_t componentCount,
			std::size_t vertexCount) const
		{
			if (!doc.accessors || accessorIndex >= doc.accessors->size())
				return mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidAccessor);
			const auto& accessor = (*doc.accessors)[accessorIndex];
			if (accessor.count != vertexCount || accessor.componentType != ComponentType::Float ||
				accessor.type != std::format("VEC{}", componentCount))
				return mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidAccessor);
			if (!doc.bufferViews || accessor.bufferView >= doc.bufferViews->size())
				return mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidBufferView);
			const auto& view = (*doc.bufferViews)[accessor.bufferView];
			const auto elementSize = componentCount * sizeof(float);
			return ValidateRange(doc, bufferData, accessor, elementSize, view.byteStride.value_or(elementSize));
		}

		// Read float attribute data directly into interleaved vertex buffer
		[[nodiscard]] std::optional<std::error_code> ReadFloatAttribute(
			const Document& doc,
			const std::vector<std::vector<std::byte>>& bufferData,
			std::size_t accessorIndex,
			std::size_t componentCount,  // 2 for vec2, 3 for vec3, 4 for vec4
			std::vector<float>& vertexData,
			std::size_t destOffset,      // Offset within vertex (in floats)
			std::size_t destStride,      // Floats per vertex
			float scale)
		{
			if (auto error = ValidateFloatAttribute(doc, bufferData, accessorIndex, componentCount,
					vertexData.size() / destStride))
				return error;
			const auto& accessor = (*doc.accessors)[accessorIndex];
			const auto& bufferView = (*doc.bufferViews)[accessor.bufferView];
			const auto& buffer = bufferData[bufferView.buffer];
			const std::size_t srcByteOffset = bufferView.byteOffset + accessor.byteOffset;
			const std::size_t srcByteStride = bufferView.byteStride.value_or(componentCount * sizeof(float));

			// Read data directly into interleaved buffer
			const std::byte* srcPtr = buffer.data() + srcByteOffset;
			for (std::size_t i = 0; i < accessor.count; ++i)
			{
				float* destPtr = vertexData.data() + (i * destStride) + destOffset;
				std::memcpy(destPtr, srcPtr, componentCount * sizeof(float));

				// Apply scale
				if (scale != 1.0f)
				{
					for (std::size_t j = 0; j < componentCount; ++j)
					{
						destPtr[j] *= scale;
					}
				}

				if (i + 1 < accessor.count)
					srcPtr += srcByteStride;
			}

			return std::nullopt;
		}

		// Read indices from accessor
		[[nodiscard]] std::optional<std::error_code> ReadIndices(
			const Document& doc,
			const std::vector<std::vector<std::byte>>& bufferData,
			std::size_t accessorIndex,
			std::vector<Index>& indices)
		{
			if (!doc.accessors || accessorIndex >= doc.accessors->size())
			{
				return mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidAccessor);
			}

			const auto& accessor = (*doc.accessors)[accessorIndex];

			if (!doc.bufferViews || accessor.bufferView >= doc.bufferViews->size())
			{
				return mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidBufferView);
			}

			const auto& bufferView = (*doc.bufferViews)[accessor.bufferView];

			if (bufferView.buffer >= bufferData.size())
			{
				return mesh::MakeErrorCode(mesh::MeshErrorCode::OutOfBounds);
			}

			const auto& buffer = bufferData[bufferView.buffer];
			const std::size_t byteOffset = bufferView.byteOffset + accessor.byteOffset;
			std::size_t elementSize;
			switch (accessor.componentType)
			{
				case ComponentType::UnsignedByte: elementSize = sizeof(std::uint8_t); break;
				case ComponentType::UnsignedShort: elementSize = sizeof(std::uint16_t); break;
				case ComponentType::UnsignedInt: elementSize = sizeof(std::uint32_t); break;
				default: return mesh::MakeErrorCode(mesh::MeshErrorCode::UnsupportedComponentType);
			}
			if (accessor.type != "SCALAR")
				return mesh::MakeErrorCode(mesh::MeshErrorCode::InvalidAccessor);
			const auto stride = bufferView.byteStride.value_or(elementSize);
			if (auto error = ValidateRange(doc, bufferData, accessor, elementSize, stride))
				return error;
			indices.resize(accessor.count);
			const std::byte* ptr = buffer.data() + byteOffset;
			for (std::size_t i = 0; i < indices.size(); ++i)
			{
				std::uint32_t value = 0;
				if (elementSize == sizeof(std::uint8_t))
				{
					std::uint8_t item;
					std::memcpy(&item, ptr, sizeof(item));
					value = item;
				}
				else if (elementSize == sizeof(std::uint16_t))
				{
					std::uint16_t item;
					std::memcpy(&item, ptr, sizeof(item));
					value = item;
				}
				else
					std::memcpy(&value, ptr, sizeof(value));
				indices[i] = static_cast<Index>(value);
				if (i + 1 < indices.size())
					ptr += stride;
			}
			return std::nullopt;
		}

		// Generate flat normals for a mesh without normals
		void GenerateFlatNormals(MeshData& meshData)
		{
			for (std::size_t i = 0; i + 2 < meshData.indices.size(); i += 3)
			{
				const auto i0 = meshData.indices[i];
				const auto i1 = meshData.indices[i + 1];
				const auto i2 = meshData.indices[i + 2];

				float* v0 = meshData.vertexData.data() + (i0 * PBR_FLOATS_PER_VERTEX);
				float* v1 = meshData.vertexData.data() + (i1 * PBR_FLOATS_PER_VERTEX);
				float* v2 = meshData.vertexData.data() + (i2 * PBR_FLOATS_PER_VERTEX);

				// Get positions
				const float e1x = v1[0] - v0[0], e1y = v1[1] - v0[1], e1z = v1[2] - v0[2];
				const float e2x = v2[0] - v0[0], e2y = v2[1] - v0[1], e2z = v2[2] - v0[2];

				// Cross product
				float nx = e1y * e2z - e1z * e2y;
				float ny = e1z * e2x - e1x * e2z;
				float nz = e1x * e2y - e1y * e2x;

				// Normalize
				const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
				if (len > 0.0f)
				{
					nx /= len;
					ny /= len;
					nz /= len;
				}
				else
				{
					nx = 0.0f;
					ny = 1.0f;
					nz = 0.0f;
				}

				// Write normals
				v0[PBR_NORMAL_OFFSET] = nx; v0[PBR_NORMAL_OFFSET + 1] = ny; v0[PBR_NORMAL_OFFSET + 2] = nz;
				v1[PBR_NORMAL_OFFSET] = nx; v1[PBR_NORMAL_OFFSET + 1] = ny; v1[PBR_NORMAL_OFFSET + 2] = nz;
				v2[PBR_NORMAL_OFFSET] = nx; v2[PBR_NORMAL_OFFSET + 1] = ny; v2[PBR_NORMAL_OFFSET + 2] = nz;
			}
		}
	};

	// Convenience function to load a GLTF/GLB file
	[[nodiscard]] inline mesh::MeshResult<mesh::LoadedMesh> LoadMesh(
		const std::filesystem::path& path,
		const mesh::MeshLoadOptions& options = {})
	{
		GLTFLoader loader;
		return loader.Load(path, options);
	}

}

