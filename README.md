# Soul Engine

![GitHub](https://img.shields.io/github/license/Synodic-Software/Soul-Engine.svg)
![Standard](https://img.shields.io/badge/C%2B%2B-20-blue.svg)


Soul Engine is a real-time visualization engine built on the back of CUDA and Vulkan. With a focus on lightweight parallelism that can be leveraged for expensive techniques, Soul Engine provides a platform for path tracing, finite element physics, and general simulation.

For more information, visit our [Wiki](https://github.com/Synodic-Software/Soul-Engine/wiki)
- - - -
## **Warning**
Soul Engine is undergoing a large user-facing refactor and is not stable. Incomplete public features will be removed in preparation for the first use of Semantic Versioning.

In the meantime expect to see the following features make their way in as we approach stability:

* Subsystem modularity
* Testing framework
* Continuous integration
* Simplified manual installation
* Automated C++/Python dependency installation
* Dynamic and static plugins
* Directory tree cleanup

Once Soul Engine hits 1.0, codebase stability will become a priority. Thank you for your patience. 

- - - -

![Tree Model](Resources/Images/Tree.png)


# Getting Started

## Runtime instrumentation

Honesty is a production dependency. The `info` example binds an Honesty
instrumentation backend at startup and sends its direct log and instrumentation
events to the same output stream. The explicit writer uses a concrete service;
the foundation default uses a shared generated binding to the same backend.
It clears the default backend and shuts it down before exiting. Applications
choose and own their own backend and sinks.
The installed CMake package locates its dependencies, including Honesty.
Make those packages available on the CMake search path and provide Slang
through its package or the Vulkan SDK.

## Python editor bindings

The optional `bindings/python` distribution exposes mesh loading, selected
import options, and an `EditorSession` to Python. A session owns one Soul
instance and an Honesty graph. Its `snapshot()` returns owned log and metric
data, and `close()` finishes active loads before shutting the graph down.
The session retains the newest requested mesh that loads successfully.
Clearing the selection invalidates pending requests; snapshots of a selected
mesh can keep it alive after the selection changes.
Development builds emit instrumentation; Release builds retain native logging
but disable instrumentation. The editor session uses mock input and window
backends and creates a Vulkan backend when its native viewport opens.
The glTF loader converts triangle indices from glTF's counterclockwise winding
to the renderer's clockwise convention, while preserving supplied normals.
The wheel includes the compiled preview shaders. Native Vulkan callers can
provide a shader directory to `VulkanRasterBackend`; otherwise it uses the
build-tree shader directory.

`mesh::MeshPreview` retains a native mesh and uploads it for preview.
`mesh::RecordPreview` also accepts an already uploaded mesh. Both use
caller-provided transforms and a frame allocator. Wait for GPU work to finish
before replacing or destroying the preview or resetting the frame allocator.
The caller owns submission and synchronization.

`RenderTargetLeases` tracks image acquisition, presentation, and resize
generations in native code. It does not allocate images or synchronize GPU
work. The caller must wait for producer and presenter access to finish before
releasing or discarding an image, and must keep retired images alive until
`CollectRetired()` returns their generation. A Vulkan target attachment also
prevents its generation from being collected until the target is removed. An
attachment must not outlive its lease tracker.

The experimental Vulkan target path records into a caller-owned image on the
engine's logical device. It supports single-sample RGBA8 images and creates its
own depth attachment. The caller supplies a recording command buffer for the
engine graphics queue, tracks the image layout, and synchronizes its producer
and presenter. Keep the image and view alive until all recorded and submitted
work and presenter access finish. `RemoveTarget()` waits for submitted device
work, but cannot protect against future submission of recorded commands.
The target path validates its acquired lease and device identity; it is not
yet connected to the editor.
Set `SOUL_TEST_VULKAN_TARGET=ON` to build its hardware tests. Also set
`SOUL_TEST_VULKAN_VALIDATION=ON` to run the swapchain resize and supplied-target
tests with the Khronos validation layer and synchronization validation. These
tests require the validation layer and fail on validation messages.
`SOUL_TEST_QT_VULKAN_DEVICE=ON` adds a windowed test that requires Qt Quick
development files. It verifies a Qt Quick window can sample a Soul-rendered
clear image on the same Vulkan device. With both test options enabled, it also
alternates an imported triangle and a clear image. That test records Soul's
rendering into Qt's command buffer and uses a same-queue timeline marker to
release and reacquire the target only after Qt finishes sampling it. It skips
an update when the previous frame is still in flight and waits for the queue
before teardown. This is a fixed-size test, not an editor integration or a
measurement of Qt's internal stalls.

1. Install the required manual dependencies
    * [Python 3.8](https://www.python.org/downloads/)
    * [Poetry](https://poetry.eustace.io/docs/#installation) 
        * Install within the global pip environement - `pip install poetry`
        * Install for your user - `curl -sSL https://raw.githubusercontent.com/sdispater/poetry/master/get-poetry.py | python`

1. Clone `Soul Engine`
    * `git clone https://github.com/Synodic-Software/Soul-Engine.git`

1. Install the dependencies and setup the tooling 
    * `poetry install`

1. Build the engine 
    * `poetry build`

1. Run the `Soul Engine` command line program
    * `soul info`

For a detailed installation process visit our Wiki's [Getting Started](https://github.com/Synodic-Software/Soul-Engine/wiki/Getting-Started)
