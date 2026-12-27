cmake_minimum_required(VERSION 4.5 FATAL_ERROR)


##############################################
#Project

project(tests
	VERSION 0.0.1
	DESCRIPTION "Tests for Soul Engine."
	LANGUAGES CXX
)

add_executable(tests)
target_compile_definitions(tests PRIVATE "SOUL_TEST_ASSET_DIR=\"${SoulEngine_SOURCE_DIR}/tests/fixtures\"")

set_target_properties(tests
	PROPERTIES
	LINKER_LANGUAGE CXX
	CXX_STANDARD 23
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS NO
)

target_link_libraries(tests
	PRIVATE
	synodic::honesty
	synodic::honesty_main
	synodic::periapsis
	synodic::soul-engine
	SDL3::SDL3
)

add_subdirectory(
	unit
)

option(SOUL_TEST_VULKAN_TARGET "Build hardware Vulkan render target tests" OFF)
option(SOUL_TEST_VULKAN_VALIDATION "Run the swapchain test with Vulkan synchronization validation" OFF)
if(SOUL_TEST_VULKAN_TARGET)
	target_sources(tests PRIVATE unit/render/test_vulkan_target.cpp)
	target_link_libraries(tests PRIVATE VulkanHppModule)
	if(SOUL_TEST_VULKAN_VALIDATION)
		foreach(_validation_case IN ITEMS resizes_swapchain writes_supplied_image)
			add_test(
				NAME "vulkan_target.sync_validation_${_validation_case}"
				COMMAND tests --filter "vulkan_target.${_validation_case}"
				WORKING_DIRECTORY $<TARGET_FILE_DIR:tests>
			)
			set_tests_properties("vulkan_target.sync_validation_${_validation_case}" PROPERTIES
				ENVIRONMENT "VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation;VK_LAYER_VALIDATE_SYNC=1;SOUL_REQUIRE_VULKAN_VALIDATION=1"
				FAIL_REGULAR_EXPRESSION "Validation Error;SYNC-HAZARD;VUID-"
			)
		endforeach()
	endif()
elseif(SOUL_TEST_VULKAN_VALIDATION)
	message(FATAL_ERROR "SOUL_TEST_VULKAN_VALIDATION requires SOUL_TEST_VULKAN_TARGET")
endif()

option(SOUL_TEST_QT_VULKAN_DEVICE "Build the Qt Vulkan shared-device test" OFF)
if(SOUL_TEST_QT_VULKAN_DEVICE)
	find_package(Qt6 REQUIRED COMPONENTS Quick Widgets)
	target_sources(tests PRIVATE unit/render/test_qt_vulkan_device.cpp)
	target_link_libraries(tests PRIVATE Qt6::Quick Qt6::Widgets VulkanHppModule)
	target_compile_definitions(tests PRIVATE SOUL_TEST_QT_VULKAN_DEVICE)
endif()

discover_tests(
	COMMAND tests
	DISCOVERY_ARGS list
	DISCOVERY_MATCH "^([^. ]+)\\.([^ ]+)$"
	TEST_NAME "\\1.\\2"
	TEST_ARGS --filter "\\1.\\2"
	BUILD_DEPENDS tests
)

if(CMAKE_CONFIGURATION_TYPES)
	set(_test_is_multi_config ON)
else()
	set(_test_is_multi_config OFF)
endif()
set(_test_dependency_file "")
if(SYNODIC_DEPENDENCIES_ROOT AND SYNODIC_BUILD_IDENTITY)
	set(_test_dependency_file
		"${SYNODIC_DEPENDENCIES_ROOT}/${SYNODIC_BUILD_IDENTITY}/deps/dependencies.cmake"
	)
	if(NOT EXISTS "${_test_dependency_file}")
		set(_test_dependency_file "")
	endif()
endif()
add_test(
	NAME test_package_consumer
	COMMAND ${CMAKE_COMMAND}
		"-DTEST_PROJECT_BINARY_DIR=${CMAKE_BINARY_DIR}"
		"-DTEST_SOURCE_DIR=${SoulEngine_SOURCE_DIR}/test_package"
		"-DTEST_GENERATOR=${CMAKE_GENERATOR}"
		"-DTEST_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
		"-DTEST_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
		"-DTEST_CONFIG=$<CONFIG>"
		"-DTEST_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
		"-DTEST_IS_MULTI_CONFIG=${_test_is_multi_config}"
		"-DTEST_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
		"-DTEST_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
		"-DTEST_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
		"-DTEST_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
		"-DTEST_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
		"-DTEST_CXX_STDLIB_MODULES_JSON=${CMAKE_CXX_STDLIB_MODULES_JSON}"
		"-DTEST_MSVC_RUNTIME_LIBRARY=${CMAKE_MSVC_RUNTIME_LIBRARY}"
		"-DTEST_DEPENDENCY_FILE=${_test_dependency_file}"
		"-DTEST_CMAKE_PREFIX_PATH=${CMAKE_PREFIX_PATH}"
		-P "${CMAKE_CURRENT_LIST_DIR}/test_package.cmake"
	BUILD_DEPENDS soul-engine
)

foreach(_slang_case IN ITEMS package preexisting absent)
	add_test(
		NAME "slang_discovery_${_slang_case}"
		COMMAND ${CMAKE_COMMAND}
			-S "${CMAKE_CURRENT_SOURCE_DIR}/slang_discovery"
			-B "${CMAKE_CURRENT_BINARY_DIR}/slang_discovery/${_slang_case}"
			-G "${CMAKE_GENERATOR}"
			"-DSOUL_CMAKE_DIR=${SoulEngine_SOURCE_DIR}/tool/cmake"
			"-DTEST_SLANG_CASE=${_slang_case}"
	)
endforeach()

# Glob all files to add a source group tree
file(GLOB_RECURSE file_list ${CMAKE_CURRENT_SOURCE_DIR}/*)

# Must be called from the target definition directory. Only matched against target source files (No nested CMakeList.txt, docs, etc).
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${file_list})

# Make the 'tests' project the default startup
set_property(
	DIRECTORY
	${CMAKE_SOURCE_DIR}
	PROPERTY
	VS_STARTUP_PROJECT tests
)
