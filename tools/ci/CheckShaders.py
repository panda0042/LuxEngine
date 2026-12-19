#!/usr/bin/env python3
"""Compile first-party Forge shaders for backends other than the host build."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SHADER_LIST = Path("Engine/Renderer/Private/Forge/Shaders/LuxForgeShaders.list")
FORGE_CANDIDATES = (Path("Engine/ThirdParty/TheForge/Common_3"), Path("external/TheForge/Common_3"))
PLATFORMS = ("VULKAN", "DIRECT3D12", "MACOS")


class ShaderCheckError(RuntimeError):
    pass


def find_forge(root, explicit=None):
    candidates = [Path(explicit)] if explicit else [root / path for path in FORGE_CANDIDATES]
    for candidate in candidates:
        if (candidate / "Tools/ForgeShadingLanguage/fsl.py").is_file():
            return candidate.resolve()
    searched = ", ".join(str(path) for path in candidates)
    raise ShaderCheckError(f"The Forge Common_3 not found (searched: {searched})")


def glslang_directory(environ, host, which):
    executable = "glslangValidator.exe" if host == "win32" else "glslangValidator"
    candidates = []
    if environ.get("FSL_COMPILER_VK"):
        candidates.append(Path(environ["FSL_COMPILER_VK"]))
    if environ.get("VULKAN_SDK"):
        sdk = Path(environ["VULKAN_SDK"])
        candidates += [sdk / "Bin", sdk / "bin"]
    found = which("glslangValidator")
    if found:
        candidates.append(Path(found).parent)
    for candidate in candidates:
        if (candidate / executable).is_file():
            return candidate
    raise ShaderCheckError("glslangValidator not found: install the Vulkan SDK or glslang-tools, "
                           "or set FSL_COMPILER_VK")


def compiler_environment(platform, forge, environ=None, host=None, which=shutil.which):
    environ = os.environ if environ is None else environ
    host = sys.platform if host is None else host
    if platform == "VULKAN":
        directory = str(glslang_directory(environ, host, which))
        return {"FSL_COMPILER_VK": directory, "FSL_COMPILER_LINUX_VK": directory}
    if platform == "DIRECT3D12":
        if host != "win32":
            raise ShaderCheckError("DIRECT3D12 shaders compile only on Windows")
        directory = forge / "Graphics/ThirdParty/OpenSource/DirectXShaderCompiler/bin/x64"
        if not (directory / "dxc.exe").is_file():
            raise ShaderCheckError(f"dxc.exe not found in {directory}")
        return {"FSL_COMPILER_DXC": str(directory)}
    if platform == "MACOS":
        if host != "darwin":
            raise ShaderCheckError("MACOS shaders compile only on macOS with xcrun metal")
        return {}
    raise ShaderCheckError(f"Unsupported shader platform: {platform}")


def compile_shaders(platform, forge, shader_list, work, compiler_env, python=sys.executable,
                    run=subprocess.run):
    command = [
        python, str(forge / "Tools/ForgeShadingLanguage/fsl.py"), str(shader_list),
        "-l", platform, "--compile",
        "-d", str(work / "generated"), "-b", str(work / "bin"),
        "-i", str(work / "intermediate"), "-I", str(forge / "Graphics/FSL"),
    ]
    status = run(command, env={**os.environ, **compiler_env}).returncode
    if status != 0:
        raise ShaderCheckError(f"{platform} shader compilation failed ({status})")
    output = work / "bin" / platform
    binaries = [path for path in output.rglob("*") if path.is_file()] if output.is_dir() else []
    if not binaries:
        raise ShaderCheckError(f"{platform} shader compilation produced no binaries")
    return binaries


def check(platforms, forge, shader_list, environ=None, host=None, which=shutil.which,
          run=subprocess.run, output=print):
    failures = 0
    for platform in platforms:
        try:
            environment = compiler_environment(platform, forge, environ, host, which)
            with tempfile.TemporaryDirectory(prefix=f"lux-shaders-{platform.lower()}-") as work:
                binaries = compile_shaders(platform, forge, shader_list, Path(work), environment,
                                           run=run)
            output(f"OK {platform}: {len(binaries)} shader binaries")
        except ShaderCheckError as error:
            failures += 1
            output(f"FAIL {platform}: {error}")
    return failures


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", action="append", choices=PLATFORMS,
                        help="backend to compile; repeat for several (default: VULKAN)")
    parser.add_argument("--forge", help="The Forge Common_3 directory")
    parser.add_argument("--shader-list", type=Path, default=ROOT / SHADER_LIST)
    arguments = parser.parse_args(argv)
    try:
        forge = find_forge(ROOT, arguments.forge)
    except ShaderCheckError as error:
        print(f"FAIL: {error}")
        return 1
    if not arguments.shader_list.is_file():
        print(f"FAIL: shader list not found: {arguments.shader_list}")
        return 1
    return 1 if check(arguments.platform or ["VULKAN"], forge, arguments.shader_list.resolve()) else 0


if __name__ == "__main__":
    sys.exit(main())
