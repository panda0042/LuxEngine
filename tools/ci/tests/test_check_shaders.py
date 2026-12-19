import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest


MODULE_PATH = Path(__file__).resolve().parents[1] / "CheckShaders.py"
SPEC = importlib.util.spec_from_file_location("check_shaders", MODULE_PATH)
shaders = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(shaders)


def touch(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"x")
    return path


def fake_compiler(status=0, binaries=("a.frag.spv", "b.vert.spv")):
    calls = []

    def run(command, env):
        calls.append((command, env))
        platform = command[command.index("-l") + 1]
        output = Path(command[command.index("-b") + 1]) / platform
        for name in binaries:
            touch(output / name)
        return subprocess.CompletedProcess(command, status)

    return run, calls


class ShaderCheckTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        self.forge = self.root / "Common_3"
        touch(self.forge / "Tools/ForgeShadingLanguage/fsl.py")
        self.shader_list = touch(self.root / "Shaders.list")

    def tearDown(self):
        self.temporary.cleanup()

    def no_tool(self, name):
        return None

    def test_forge_discovery_prefers_ci_checkout_and_reports_missing_source(self):
        ci = self.root / "Engine/ThirdParty/TheForge/Common_3"
        local = self.root / "external/TheForge/Common_3"
        touch(local / "Tools/ForgeShadingLanguage/fsl.py")
        self.assertEqual(shaders.find_forge(self.root), local.resolve())
        touch(ci / "Tools/ForgeShadingLanguage/fsl.py")
        self.assertEqual(shaders.find_forge(self.root), ci.resolve())
        with self.assertRaisesRegex(shaders.ShaderCheckError, "not found"):
            shaders.find_forge(self.root / "missing")

    def test_vulkan_compiler_comes_from_override_sdk_or_path(self):
        override = touch(self.root / "override/glslangValidator").parent
        sdk = self.root / "sdk"
        touch(sdk / "Bin/glslangValidator.exe")
        on_path = touch(self.root / "path/glslangValidator")

        env = shaders.compiler_environment("VULKAN", self.forge, {"FSL_COMPILER_VK": str(override)},
                                           "linux", self.no_tool)
        self.assertEqual(env, {"FSL_COMPILER_VK": str(override), "FSL_COMPILER_LINUX_VK": str(override)})
        env = shaders.compiler_environment("VULKAN", self.forge, {"VULKAN_SDK": str(sdk)}, "win32",
                                           self.no_tool)
        self.assertEqual(env["FSL_COMPILER_VK"], str(sdk / "Bin"))
        env = shaders.compiler_environment("VULKAN", self.forge, {}, "linux", lambda name: str(on_path))
        self.assertEqual(env["FSL_COMPILER_LINUX_VK"], str(on_path.parent))

    def test_unavailable_compilers_fail_with_actionable_messages(self):
        with self.assertRaisesRegex(shaders.ShaderCheckError, "glslangValidator not found"):
            shaders.compiler_environment("VULKAN", self.forge, {}, "linux", self.no_tool)
        with self.assertRaisesRegex(shaders.ShaderCheckError, "only on Windows"):
            shaders.compiler_environment("DIRECT3D12", self.forge, {}, "linux", self.no_tool)
        with self.assertRaisesRegex(shaders.ShaderCheckError, "dxc.exe not found"):
            shaders.compiler_environment("DIRECT3D12", self.forge, {}, "win32", self.no_tool)
        with self.assertRaisesRegex(shaders.ShaderCheckError, "only on macOS"):
            shaders.compiler_environment("MACOS", self.forge, {}, "win32", self.no_tool)
        touch(self.forge / "Graphics/ThirdParty/OpenSource/DirectXShaderCompiler/bin/x64/dxc.exe")
        self.assertIn("FSL_COMPILER_DXC",
                      shaders.compiler_environment("DIRECT3D12", self.forge, {}, "win32", self.no_tool))
        self.assertEqual(shaders.compiler_environment("MACOS", self.forge, {}, "darwin", self.no_tool), {})

    def test_compile_passes_fsl_arguments_and_counts_binaries(self):
        run, calls = fake_compiler()
        binaries = shaders.compile_shaders("VULKAN", self.forge, self.shader_list, self.root / "work",
                                           {"FSL_COMPILER_VK": "vk"}, python="py", run=run)
        self.assertEqual(len(binaries), 2)
        command, env = calls[0]
        self.assertEqual(command[:3], ["py", str(self.forge / "Tools/ForgeShadingLanguage/fsl.py"),
                                       str(self.shader_list)])
        self.assertEqual(command[command.index("-l") + 1], "VULKAN")
        self.assertIn("--compile", command)
        self.assertEqual(command[command.index("-I") + 1], str(self.forge / "Graphics/FSL"))
        self.assertEqual(env["FSL_COMPILER_VK"], "vk")

    def test_compiler_failure_and_empty_output_are_errors(self):
        run, _ = fake_compiler(status=3)
        with self.assertRaisesRegex(shaders.ShaderCheckError, r"failed \(3\)"):
            shaders.compile_shaders("VULKAN", self.forge, self.shader_list, self.root / "a", {}, run=run)
        run, _ = fake_compiler(binaries=())
        with self.assertRaisesRegex(shaders.ShaderCheckError, "no binaries"):
            shaders.compile_shaders("VULKAN", self.forge, self.shader_list, self.root / "b", {}, run=run)

    def test_check_reports_every_platform_and_counts_failures(self):
        touch(self.root / "vk/glslangValidator")
        run, calls = fake_compiler()
        lines = []
        failures = shaders.check(["DIRECT3D12", "VULKAN"], self.forge, self.shader_list,
                                 {"FSL_COMPILER_VK": str(self.root / "vk")}, "linux", self.no_tool,
                                 run, lines.append)
        self.assertEqual(failures, 1)
        self.assertEqual(len(calls), 1)
        self.assertTrue(lines[0].startswith("FAIL DIRECT3D12"))
        self.assertEqual(lines[1], "OK VULKAN: 2 shader binaries")


if __name__ == "__main__":
    unittest.main()
