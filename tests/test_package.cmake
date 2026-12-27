if(NOT DEFINED TEST_CONFIG OR TEST_CONFIG STREQUAL "")
	set(TEST_CONFIG "${TEST_BUILD_TYPE}")
endif()
if(TEST_CONFIG STREQUAL "")
	message(FATAL_ERROR "The installed-package test requires a configuration.")
endif()

string(TOLOWER "${TEST_CONFIG}" _config_key)
set(_test_root "${TEST_PROJECT_BINARY_DIR}/test_package/${_config_key}")
set(_install_prefix "${_test_root}/install")
set(_consumer_binary_dir "${_test_root}/consumer")
find_program(_ctest_command NAMES ctest REQUIRED)

execute_process(
	COMMAND "${CMAKE_COMMAND}" --install "${TEST_PROJECT_BINARY_DIR}"
		--prefix "${_install_prefix}" --config "${TEST_CONFIG}"
	RESULT_VARIABLE _install_result
)
if(NOT _install_result EQUAL 0)
	message(FATAL_ERROR "Installing Soul Engine for its consumer failed.")
endif()

set(_prefix_path "${_install_prefix}")
if(TEST_CMAKE_PREFIX_PATH)
	list(APPEND _prefix_path ${TEST_CMAKE_PREFIX_PATH})
endif()
string(REPLACE ";" "\\;" _escaped_prefix_path "${_prefix_path}")
set(_configure_args
	-G "${TEST_GENERATOR}"
	"-DCMAKE_PREFIX_PATH=${_escaped_prefix_path}"
)
if(TEST_GENERATOR_PLATFORM)
	list(APPEND _configure_args -A "${TEST_GENERATOR_PLATFORM}")
endif()
if(TEST_GENERATOR_TOOLSET)
	list(APPEND _configure_args -T "${TEST_GENERATOR_TOOLSET}")
endif()
if(TEST_TOOLCHAIN_FILE)
	list(APPEND _configure_args "-DCMAKE_TOOLCHAIN_FILE=${TEST_TOOLCHAIN_FILE}")
endif()
if(TEST_MAKE_PROGRAM)
	list(APPEND _configure_args "-DCMAKE_MAKE_PROGRAM=${TEST_MAKE_PROGRAM}")
endif()
if(TEST_CXX_COMPILER AND NOT TEST_GENERATOR MATCHES "^Visual Studio")
	list(APPEND _configure_args "-DCMAKE_CXX_COMPILER=${TEST_CXX_COMPILER}")
endif()
if(TEST_CXX_FLAGS)
	list(APPEND _configure_args "-DCMAKE_CXX_FLAGS=${TEST_CXX_FLAGS}")
endif()
if(TEST_EXE_LINKER_FLAGS)
	list(APPEND _configure_args "-DCMAKE_EXE_LINKER_FLAGS=${TEST_EXE_LINKER_FLAGS}")
endif()
if(TEST_CXX_STDLIB_MODULES_JSON)
	list(APPEND _configure_args "-DCMAKE_CXX_STDLIB_MODULES_JSON=${TEST_CXX_STDLIB_MODULES_JSON}")
endif()
if(TEST_MSVC_RUNTIME_LIBRARY)
	list(APPEND _configure_args "-DCMAKE_MSVC_RUNTIME_LIBRARY=${TEST_MSVC_RUNTIME_LIBRARY}")
endif()
if(TEST_DEPENDENCY_FILE)
	list(APPEND _configure_args "-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=${TEST_DEPENDENCY_FILE}")
endif()
if(TEST_IS_MULTI_CONFIG)
	list(APPEND _configure_args "-DCMAKE_CONFIGURATION_TYPES=${TEST_CONFIG}")
else()
	list(APPEND _configure_args "-DCMAKE_BUILD_TYPE=${TEST_CONFIG}")
endif()

execute_process(
	COMMAND "${CMAKE_COMMAND}" -S "${TEST_SOURCE_DIR}" -B "${_consumer_binary_dir}" ${_configure_args}
	RESULT_VARIABLE _configure_result
)
if(NOT _configure_result EQUAL 0)
	message(FATAL_ERROR "Configuring the installed Soul Engine consumer failed.")
endif()
foreach(_missing IN ITEMS honesty slang)
	execute_process(
		COMMAND "${CMAKE_COMMAND}" -S "${TEST_SOURCE_DIR}" -B "${_test_root}/missing-dependency/${_missing}"
			${_configure_args} "-DTEST_MISSING_DEPENDENCY=${_missing}"
		RESULT_VARIABLE _optional_result
	)
	if(NOT _optional_result EQUAL 0)
		message(FATAL_ERROR "Optional Soul Engine discovery did not handle missing ${_missing}.")
	endif()
endforeach()
execute_process(
	COMMAND "${CMAKE_COMMAND}" --build "${_consumer_binary_dir}" --config "${TEST_CONFIG}"
	RESULT_VARIABLE _build_result
)
if(NOT _build_result EQUAL 0)
	message(FATAL_ERROR "Building the installed Soul Engine consumer failed.")
endif()
execute_process(
	COMMAND "${_ctest_command}" --test-dir "${_consumer_binary_dir}"
		--build-config "${TEST_CONFIG}" --output-on-failure --no-tests=error
	RESULT_VARIABLE _test_result
)
if(NOT _test_result EQUAL 0)
	message(FATAL_ERROR "Running the installed Soul Engine consumer failed.")
endif()
