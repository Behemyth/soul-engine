cmake_minimum_required(VERSION 4.5 FATAL_ERROR)

set(CMAKE_CXX_MODULE_STD ON)

# Set CMake tools location
list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/tool/cmake)

# #############################################
# Project
project(SoulEngine
	VERSION 0.0.1
	DESCRIPTION "Real-time simulation and rendering engine."
	LANGUAGES CXX
)

# #############################################
# Dependencies
find_package(portability REQUIRED)
find_package(periapsis REQUIRED)
find_package(cppaste REQUIRED)
find_package(honesty CONFIG REQUIRED)
find_package(SDL3 REQUIRED)
find_package(glaze REQUIRED)
find_package(freetype REQUIRED)
find_package(meshoptimizer REQUIRED)
find_package(VulkanHeaders REQUIRED)
find_package(VulkanLoader REQUIRED)
find_package(VulkanMemoryAllocator REQUIRED)

# Vulkan-Hpp's module interfaces ship alongside the Conan vulkan-headers
find_path(Vulkan_INCLUDE_DIR NAMES vulkan/vulkan.cppm REQUIRED)

include(soul_slang)
soul_find_slang()
if(NOT SOUL_SLANG_FOUND)
	message(FATAL_ERROR
		"Slang not found. Install the Vulkan SDK (see tool/porringer/porringer.json), "
		"or set SLANG_ROOT to an unpacked Slang release."
	)
endif()

# #############################################
# Options
option(BUILD_TESTING "Build the tests verifying functionality" ${PROJECT_IS_TOP_LEVEL})
option(BUILD_EXAMPLES "Build example projects" ${PROJECT_IS_TOP_LEVEL})

option(BUILD_SHARED_LIBS "Build shared library" OFF) # TODO: Implement use of this option
option(SOUL_ENABLE_SHADER_HOT_RELOAD "Enable shader hot-reload support with file watching" ${PROJECT_IS_TOP_LEVEL})
option(BUILD_CPU_COMPUTE "Build the OpenCL Compute backend" ON) # TODO: Implement use of this option
option(BUILD_CUDA_COMPUTE "Build the CUDA Compute backend" ${CUDA_FOUND}) # TODO: Implement use of this option
option(BUILD_OPENCL_COMPUTE "Build the OpenCL Compute backend" ${OpenCL_FOUND}) # TODO: Implement use of this option
option(BUILD_VULKAN_RASTER "Build the Vulkan Raster backend" ON) # TODO: Implement use of this option
option(BUILD_FIBER_SCHEDULER "Build the Fiber Scheduler backend" OFF)
option(BUILD_ENTITY_GRAPH "Build the Entity Graph backend" ON)
option(BUILD_GLTF_LOADER "Build the GLTF mesh loader backend" ON)

# #############################################
# Project Target

# Normalize Vulkan include path to use forward slashes (fixes CMake escape issues on Windows)
file(TO_CMAKE_PATH "${Vulkan_INCLUDE_DIR}" Vulkan_INCLUDE_DIR_NORMALIZED)

add_library(VulkanHppModule)
target_sources(VulkanHppModule PUBLIC
	FILE_SET CXX_MODULES
	BASE_DIRS "${Vulkan_INCLUDE_DIR_NORMALIZED}"
	FILES
	"${Vulkan_INCLUDE_DIR_NORMALIZED}/vulkan/vulkan_video.cppm"
	"${Vulkan_INCLUDE_DIR_NORMALIZED}/vulkan/vulkan.cppm"
)
target_compile_features(VulkanHppModule PUBLIC cxx_std_23)
target_compile_definitions(VulkanHppModule PUBLIC
	VULKAN_HPP_CXX_MODULE_EXPERIMENTAL_WARNING
	VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1

	# Note: Do NOT define VK_NO_PROTOTYPES - VMA and bootstrap need static prototypes
)
target_link_libraries(VulkanHppModule PUBLIC Vulkan::Loader)

add_library(soul-engine)
add_library(synodic::soul-engine ALIAS soul-engine)

set_target_properties(soul-engine
	PROPERTIES
	LINKER_LANGUAGE CXX
	CXX_EXTENSIONS OFF
	CUDA_SEPARABLE_COMPILATION ON
	CXX_STANDARD 23
	CXX_STANDARD_REQUIRED ON
	USE_FOLDERS ON
)

target_compile_features(soul-engine PUBLIC cxx_std_23)

target_link_libraries(soul-engine
	PUBLIC
	synodic::cppaste
	synodic::honesty_runtime
	PRIVATE
	synodic::periapsis
	synodic::portability
	SDL3::SDL3
	GPUOpen::VulkanMemoryAllocator
	VulkanHppModule
	slang::slang
	Freetype::Freetype
	meshoptimizer::meshoptimizer
)

# Conditionally define SOUL_ENABLE_SHADER_HOT_RELOAD macro
if(SOUL_ENABLE_SHADER_HOT_RELOAD)
	target_compile_definitions(soul-engine PRIVATE SOUL_ENABLE_SHADER_HOT_RELOAD)
endif()

# Conditionally link glaze for GLTF mesh loading
if(BUILD_GLTF_LOADER)
	target_link_libraries(soul-engine PRIVATE glaze::glaze)
endif()

# Create file set for C++20 modules
target_sources(soul-engine
	PUBLIC
	FILE_SET CXX_MODULES FILES
)

# #############################################
# Sources
add_subdirectory(
	src
)

# #############################################
# Shader Compilation
include(shader_compilation)
find_slang_compiler()

# Set shader directories
cmake_path(SET SHADER_SOURCE_DIR NORMALIZE "${CMAKE_SOURCE_DIR}/resources/shaders")
cmake_path(SET SHADER_OUTPUT_DIR NORMALIZE "${CMAKE_BINARY_DIR}/shaders")

# Auto-compile all shaders in the shaders directory
# Discovers .slang files, parses [shader("stage")] attributes, compiles each entry point
# Output: <shader_name>.<stage>.spv (e.g., triangle.vertex.spv, triangle.fragment.spv)
message(STATUS "Discovering shaders in ${SHADER_SOURCE_DIR}...")
compile_slang_shaders(
	TARGET soul-shaders
	SOURCE_DIR "${SHADER_SOURCE_DIR}"
	OUTPUT_DIR "${SHADER_OUTPUT_DIR}"
)

# Make soul-engine depend on shaders being compiled
add_dependencies(soul-engine soul-shaders)

# Store shader output directory for use in code (cmake_path uses forward slashes)
target_compile_definitions(soul-engine PRIVATE
	SOUL_SHADER_DIR="${SHADER_OUTPUT_DIR}"
)

# NOTE: For IDE setups that do not use CMake directly, we setup all IDE directories to mimic
# their system directory structure. See https://gitlab.kitware.com/cmake/cmake/-/issues/25992
file(GLOB_RECURSE file_list ${CMAKE_CURRENT_SOURCE_DIR}/src/*)

# Must be called from the target definition directory. Only matched against 'target_sources'
# files (No nested CMakeList.txt, docs, etc).
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/src FILES ${file_list})

# #############################################
# Sub-projects
if(BUILD_TESTING AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests)
	# Do not include CTest because it adds targets and integrations we do not want to support
	enable_testing()

	add_subdirectory(tests)
endif()

if(BUILD_EXAMPLES AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/examples)
	add_subdirectory(examples)
endif()

# Installation
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(DIRECTORY "${SHADER_OUTPUT_DIR}/"
	DESTINATION "${CMAKE_INSTALL_DATADIR}/soul-engine/shaders"
	FILES_MATCHING PATTERN "*.spv"
)

# Generate package config files
write_basic_package_version_file(
	soul-engineConfigVersion.cmake
	VERSION ${PROJECT_VERSION}
	COMPATIBILITY SameMajorVersion
)

configure_package_config_file(
	tool/cmake/soul-engineConfig.cmake.in
	soul-engineConfig.cmake
	INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/soul-engine
	PATH_VARS CMAKE_INSTALL_DATADIR
)

install(TARGETS soul-engine VulkanHppModule ${VULKAN_MODULE_EXPORT_TARGET}
	EXPORT soul-engineTargets
	ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
	LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
	RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}

	FILE_SET CXX_MODULES DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/soul-engine
)

# Create empty include directory to satisfy CMake's exported target requirements
# (module-only library with no headers, but CMake expects the directory to exist)
install(DIRECTORY DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# Export and package configuration
install(EXPORT soul-engineTargets
	FILE soul-engineTargets.cmake
	NAMESPACE synodic::
	DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/soul-engine
	CXX_MODULES_DIRECTORY cxx-modules
)

install(
	FILES
	${CMAKE_CURRENT_BINARY_DIR}/soul-engineConfig.cmake
	${CMAKE_CURRENT_BINARY_DIR}/soul-engineConfigVersion.cmake
	${CMAKE_CURRENT_SOURCE_DIR}/tool/cmake/soul_slang.cmake
	DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/soul-engine
)

set(soul_engine_BUILD_PACKAGE_DIR ${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/cmake/soul-engine)
file(GENERATE OUTPUT "${soul_engine_BUILD_PACKAGE_DIR}/soul-engineBuildTree.cmake"
	CONTENT "set(soul-engine_SHADER_DIR [==[${SHADER_OUTPUT_DIR}]==])\n")
export(EXPORT soul-engineTargets
	FILE ${soul_engine_BUILD_PACKAGE_DIR}/soul-engineTargets.cmake
	NAMESPACE synodic::
	CXX_MODULES_DIRECTORY cxx-modules
)
configure_file(${CMAKE_CURRENT_BINARY_DIR}/soul-engineConfig.cmake
	${soul_engine_BUILD_PACKAGE_DIR}/soul-engineConfig.cmake COPYONLY)
configure_file(${CMAKE_CURRENT_BINARY_DIR}/soul-engineConfigVersion.cmake
	${soul_engine_BUILD_PACKAGE_DIR}/soul-engineConfigVersion.cmake COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/tool/cmake/soul_slang.cmake
	${soul_engine_BUILD_PACKAGE_DIR}/soul_slang.cmake COPYONLY)
