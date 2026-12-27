if(NOT TARGET slang::slang)
	add_library(slang::slang INTERFACE IMPORTED)
endif()
set(SLANGC_EXECUTABLE "package-slangc")
