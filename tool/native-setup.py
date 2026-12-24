"""Provide Slang to a continuous integration lane.

A developer machine gets Slang from the Vulkan SDK, which the Porringer manifest installs. A runner
image has no Vulkan SDK, and none is published for Linux on ARM64. A lane therefore downloads the Slang
release that the SDK ships. The shared native check runs this script before it prepares dependencies.

The script exports ``SLANG_ROOT``, where CMake's ``find_package(slang)`` looks, and adds Slang's ``bin``
directory to the search path so that tests on Windows load ``slang.dll``.
"""

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.request
from pathlib import Path

# Keep this equal to the Slang version in the Vulkan SDK that tool/porringer/porringer.json installs.
VERSION = '2026.13.1'

# The release archive and its SHA-256 for each operating system and architecture of a build identity.
ARCHIVES = {
    'windows-x64': ('windows-x86_64.zip', 'fa1c9bcab2cdcd3626f7a1e250dd35d606c1b84745b64627f1dd63fca3746a70'),
    'windows-arm64': ('windows-aarch64.zip', 'd34469404f092b8ac9fd6b11fb6e1bd653ab03b9a8e5cbfb694707b3f08e7f75'),
    'linux-x64': ('linux-x86_64.tar.gz', 'c1ed948af94c6fd2034cc0f82f6892b8b287d5362939758cb4955676f26d893e'),
    'linux-arm64': ('linux-aarch64.tar.gz', '26381afaa9bd5a41620b5bde63a175682e1fdc740efbd7b6a72c7351b4526464'),
    'macos-arm64': ('macos-aarch64.tar.gz', 'cf58b42ba87f66f58e0de297da57f4a5c92d00b7e7f38a708d2a4244abd8d003'),
}


def install(identity: str, parent: Path) -> Path:
    """Download, verify, and unpack the Slang release for a build identity.

    Args:
        identity: The build identity, such as ``linux-arm64-clang-libcxx``.
        parent: The directory that receives the archive and the unpacked release.

    Returns:
        The root of the unpacked release.
    """
    platform = '-'.join(identity.split('-')[:2])
    if platform not in ARCHIVES:
        raise SystemExit(f'No Slang release is recorded for {identity!r}. Add its archive to {Path(__file__).name}.')

    suffix, expected = ARCHIVES[platform]
    name = f'slang-{VERSION}-{suffix}'
    url = f'https://github.com/shader-slang/slang/releases/download/v{VERSION}/{name}'
    archive = parent / name
    parent.mkdir(parents=True, exist_ok=True)

    print(f'Downloading {url}', flush=True)
    digest = hashlib.sha256()
    with urllib.request.urlopen(url, timeout=120) as response, archive.open('wb') as file:
        while chunk := response.read(1 << 20):
            digest.update(chunk)
            file.write(chunk)
    if digest.hexdigest() != expected:
        raise SystemExit(f'{name} has SHA-256 {digest.hexdigest()}, not the recorded {expected}.')

    root = parent / f'slang-{VERSION}'
    shutil.rmtree(root, ignore_errors=True)
    shutil.unpack_archive(archive, root)
    archive.unlink()
    return root


def main() -> None:
    """Install Slang for the lane's identity and tell later steps where it is."""
    identity = sys.argv[1] if len(sys.argv) > 1 else os.environ.get('NATIVE_IDENTITY', '')
    if not identity:
        raise SystemExit('Pass a build identity, or set NATIVE_IDENTITY.')

    if identity == 'windows-arm64-msvc':
        subprocess.run([sys.executable, str(Path(__file__).with_name('arm64-vulkan-probe.py'))], check=True)

    root = install(identity, Path(os.environ.get('RUNNER_TEMP') or tempfile.gettempdir()) / 'soul-engine-host')
    binaries = root / 'bin'
    if not (root / 'include' / 'slang.h').is_file() or not binaries.is_dir():
        raise SystemExit(f'The Slang release in {root} does not have the expected layout.')

    print(f'SLANG_ROOT={root}')
    print(f'PATH+={binaries}')
    if 'GITHUB_ENV' in os.environ and 'GITHUB_PATH' in os.environ:
        with open(os.environ['GITHUB_ENV'], 'a', encoding='utf-8') as file:
            file.write(f'SLANG_ROOT={root}\n')
        with open(os.environ['GITHUB_PATH'], 'a', encoding='utf-8') as file:
            file.write(f'{binaries}\n')


if __name__ == '__main__':
    main()
