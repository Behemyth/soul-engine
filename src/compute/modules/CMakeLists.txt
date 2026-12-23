cmake_minimum_required(VERSION 4.5 FATAL_ERROR)

##############################################
#Compute Platforms

if(BUILD_CPU_COMPUTE)

    add_subdirectory("cpu")

endif()

# Mock backend for testing
add_subdirectory("mock")

if(BUILD_CUDA_COMPUTE)

    add_subdirectory("cuda")

endif()


if(BUILD_OPENCL_COMPUTE)

    add_subdirectory("opencl")

endif()

target_compile_definitions(soul-engine
    PRIVATE
        CUDA_COMPUTE=BUILD_CUDA_COMPUTE
        OPENCL_COMPUTE=BUILD_OPENCL_COMPUTE
)
