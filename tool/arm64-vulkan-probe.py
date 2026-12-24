import os
import subprocess
import sys
from pathlib import Path


def main() -> None:
    conan = Path(sys.executable).parent / "conan.exe"
    root = Path(os.environ["RUNNER_TEMP"]) / "vulkan-generator-probe"
    root.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    environment["CONAN_HOME"] = str(root / "conan-home")
    subprocess.run([str(conan), "profile", "detect"], env=environment, check=True)

    common = [
        str(conan), "install", "--requires=vulkan-loader/1.4.357.0",
        "--build=missing", "--build=vulkan-loader/*",
        "-s:a", "os=Windows", "-s:a", "arch=armv8", "-s:a", "compiler=msvc",
        "-s:a", "compiler.version=195", "-s:a", "compiler.runtime=dynamic",
        "-s:a", "compiler.cppstd=23",
        "-c", f"tools.cmake:cmake_program={os.environ['CMAKE_BINARY']}",
    ]
    results = []
    ninja_preprocessor_error = False
    for label, generator, build_type in (
        ("ninja-release", "Ninja Multi-Config", "Release"),
        ("visual-studio-release", "Visual Studio 18 2026", "Release"),
        ("visual-studio-debug", "Visual Studio 18 2026", "Debug"),
    ):
        command = [
            *common, "-s:h", f"build_type={build_type}",
            "-c", f"tools.cmake.cmaketoolchain:generator={generator}",
            "--output-folder", str(root / label),
        ]
        print(f"Vulkan generator probe: {label}", flush=True)
        result = subprocess.run(
            command, env=environment, text=True, encoding="utf-8", errors="replace",
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=3600, check=False,
        )
        lines = result.stdout.splitlines()
        if label == "ninja-release":
            ninja_preprocessor_error = any(
                "unknown_ext_chain_marmasm.asm" in line and "error A2230" in line for line in lines
            )
        matches = [
            line for line in lines
            if "RUN:" in line or "Found assembler:" in line or "error A2230" in line
            or "ERROR:" in line or "Install finished successfully" in line
        ]
        print("\n".join(matches[:40]), flush=True)
        if result.returncode:
            print("\n".join(lines[-20:]), flush=True)
        print(f"Vulkan generator probe {label}: exit {result.returncode}", flush=True)
        results.append(result.returncode)
    if results[0] == 0 or not ninja_preprocessor_error or results[1:] != [0, 0]:
        raise SystemExit("Vulkan generator comparison did not produce the expected results")


if __name__ == "__main__":
    main()
