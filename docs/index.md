# Soul Engine Documentation

Soul Engine is a modern C++23 game engine with a focus on GPU-driven rendering using Vulkan.

## Core Features

- **GPU-Driven Rendering** — Mesh shader pipeline with meshlet-based geometry
- **Modern C++** — C++23 modules throughout the codebase
- **Frame Graph** — Automatic resource management and synchronization
- **Bindless Design** — Descriptor indexing for textures and buffers
- **Slang Shaders** — Modern shader language with hot-reload support

## Documentation

### Rendering

- [Mesh Shaders](mesh-shaders.md) — GPU-driven meshlet rendering with `VK_EXT_mesh_shader`
- [Render Graph](render-graph.md) — Frame graph system for pass management

### Shaders

- [Shader Architecture](shader-architecture.md) — Compiler backend design
- [Shader Compilation](shader-compilation.md) — Build-time and runtime compilation
- [Shader Type Safety](shader-type-safety.md) — Type validation between CPU and GPU

### Resources

- [Asset Loading](asset-loading.md) — glTF and asset pipeline

## Quick Start

```cpp
#include <synodic.soul.engine>

int main()
{
    auto& soul = synodic::soul::GetSoul();
    
    // Initialize engine
    soul.Initialize({
        .appName = "My Application",
        .windowWidth = 1920,
        .windowHeight = 1080
    });
    
    // Main loop
    while (soul.IsRunning())
    {
        soul.Update();
        soul.Render();
    }
    
    return 0;
}
```

## Requirements

- **Vulkan 1.3+** with mesh shader extension
- **MSVC 19.40+** (Visual Studio 2022 17.10+) for C++23 modules
- **Python 3.15+** and **PDM** for project tooling
- **CMake 4.5.0-rc1+** and **Ninja**
- **Conan 2.x** for dependency management

## Building

Install the native tooling:

```bash
pdm install -G native
```

Export the recipes pinned in [`tool/first-party.toml`](../tool/first-party.toml)
into the active Conan cache. The native CI workflow uses the shared export
script. To use the same validated revision locally:

```bash
git clone https://github.com/Behemyth/.github.git ../synodic-native-workflow
git -C ../synodic-native-workflow checkout --detach ecb3dbbec1d0a1d46725b9fb2b13933074f4712d
pdm run python -B ../synodic-native-workflow/.github/scripts/first_party.py export --pins tool/first-party.toml --checkouts build/first-party-checkouts --output build/first-party-evidence
```

With the matching compiler environment active, prepare dependencies and run a
workflow:

```bash
pdm run prepare
pdm run cmake --workflow --preset development
```

The `development`, `debug`, and `release` workflows each configure, build, and
test one configuration. On Windows or Linux ARM64, use `arm64-development`,
`arm64-debug`, or `arm64-release` after preparing that identity. Run
`pdm run cmake --list-presets=all` to list the available presets.
