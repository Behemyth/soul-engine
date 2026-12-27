function(soul_find_slang)
	find_package(slang CONFIG QUIET)

	if(NOT TARGET slang::slang AND DEFINED ENV{VULKAN_SDK})
		cmake_path(SET _soul_vulkan_sdk NORMALIZE "$ENV{VULKAN_SDK}")
		find_path(SLANG_INCLUDE_DIR
			NAMES slang.h
			PATHS "${_soul_vulkan_sdk}/Include/slang"
			NO_DEFAULT_PATH
		)
		find_library(SLANG_LIBRARY
			NAMES slang
			PATHS "${_soul_vulkan_sdk}/Lib"
			NO_DEFAULT_PATH
		)
		if(SLANG_INCLUDE_DIR AND SLANG_LIBRARY)
			add_library(slang::slang UNKNOWN IMPORTED)
			set_target_properties(slang::slang PROPERTIES
				IMPORTED_LOCATION "${SLANG_LIBRARY}"
				INTERFACE_INCLUDE_DIRECTORIES "${SLANG_INCLUDE_DIR}"
			)
		endif()
	endif()

	if(TARGET slang::slang)
		set(SOUL_SLANG_FOUND TRUE PARENT_SCOPE)
		if(DEFINED SLANGC_EXECUTABLE)
			set(SLANGC_EXECUTABLE "${SLANGC_EXECUTABLE}" PARENT_SCOPE)
		endif()
	else()
		set(SOUL_SLANG_FOUND FALSE PARENT_SCOPE)
	endif()
endfunction()
