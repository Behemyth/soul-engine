cmake_minimum_required(VERSION 4.5 FATAL_ERROR)
set(CMAKE_CXX_MODULE_STD ON)
project(soul_engine_python LANGUAGES CXX)

find_package(Python 3.15 REQUIRED COMPONENTS Interpreter Development.Module)
execute_process(
	COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
	OUTPUT_VARIABLE nanobind_ROOT
	OUTPUT_STRIP_TRAILING_WHITESPACE
	COMMAND_ERROR_IS_FATAL ANY
)
find_package(nanobind CONFIG REQUIRED)
find_package(soul-engine CONFIG REQUIRED)
if(NOT IS_DIRECTORY "${soul-engine_SHADER_DIR}")
	message(FATAL_ERROR "Soul Engine shader directory is missing: ${soul-engine_SHADER_DIR}")
endif()

nanobind_add_module(_native src/native.cpp)
target_link_libraries(_native PRIVATE synodic::soul-engine Vulkan::Headers)
target_compile_features(_native PRIVATE cxx_std_23)

add_custom_command(TARGET _native POST_BUILD
	COMMAND "${Python_EXECUTABLE}" -m nanobind.stubgen
		-i "$<TARGET_FILE_DIR:_native>" -m _native
		-o "${CMAKE_CURRENT_BINARY_DIR}/_native.pyi"
	VERBATIM
)
install(TARGETS _native LIBRARY DESTINATION soul_engine RUNTIME DESTINATION soul_engine)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/_native.pyi" DESTINATION soul_engine)
install(DIRECTORY "${soul-engine_SHADER_DIR}/" DESTINATION soul_engine/shaders
	FILES_MATCHING PATTERN "*.spv")
install(FILES include/soul_editor_bridge.h DESTINATION soul_engine/include)
