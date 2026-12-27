from conan.tools.cmake import CMake, CMakeConfigDeps, CMakeToolchain
from conan.tools.files import copy

import os

from conanfile_base import CPPythonBase


class SoulEnginePythonPackage(CPPythonBase):
    """Conan recipe for soul-engine-python."""

    name = "soul-engine-python"
    version = "0.0.1"
    settings = "os", "compiler", "build_type", "arch"
    exports = "conanfile_base.py"

    def requirements(self):
        """Declare package dependencies.

        CPPython managed dependencies are inherited from CPPythonBase.
        Add your custom requirements here.
        """
        super().requirements()  # Get CPPython managed dependencies
        # Add your custom requirements here

    def build_requirements(self):
        """Declare build and tool dependencies.

        Add your custom build requirements here.
        """
        super().build_requirements()
        # Add your custom build requirements here

    def layout(self):
        """Configure build folder layout.

        CPPython managed layout is inherited from CPPythonBase.
        Override if you need custom folder settings.
        """
        super().layout()  # Get CPPython managed layout

    def generate(self):
        deps = CMakeConfigDeps(self)
        deps.generate()
        tc = CMakeToolchain(self)
        tc.user_presets_path = None
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        cmake = CMake(self)
        cmake.install()

    def package_info(self):
        # Use native CMake config files to preserve FILE_SET information for C++ modules
        # This tells CMakeConfigDeps to skip generating files and use the package's native config
        self.cpp_info.set_property("cmake_find_mode", "none")
        # Point CMakeConfigDeps to the directory containing the native config files
        # so conan_cmakedeps_paths.cmake populates the search paths for find_package()
        self.cpp_info.builddirs.append(os.path.join("lib", "cmake", self.name))

    def export_sources(self):
        copy(self, "CMakeLists.txt", src=self.recipe_folder, dst=self.export_sources_folder)
        copy(self, "src/*", src=self.recipe_folder, dst=self.export_sources_folder)
        copy(self, "cmake/*", src=self.recipe_folder, dst=self.export_sources_folder)
