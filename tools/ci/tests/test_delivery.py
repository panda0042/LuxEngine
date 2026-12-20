import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from CheckDelivery import GPU_CASES, build_issues, gpu_issues


class DeliveryTests(unittest.TestCase):
    def test_untracked_inputs_and_missing_subdir(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "CMakeLists.txt").write_text("add_subdirectory(demo)\ninclude(cmake/extra.cmake)\n")
            tracked = {"CMakeLists.txt"}
            self.assertEqual(len(build_issues(root, tracked, set())), 2)
            tracked.update({"demo/CMakeLists.txt", "cmake/extra.cmake"})
            (root / "demo").mkdir()
            (root / "demo/CMakeLists.txt").touch()
            (root / "cmake").mkdir()
            (root / "cmake/extra.cmake").touch()
            self.assertEqual(build_issues(root, tracked, set()), [])
            self.assertEqual(len(build_issues(root, tracked, {"Engine/New.hpp"})), 1)

    def test_scene_layer_build_inputs(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            untracked = {"scenes/Mere/SceneLayer.cpp", "scenes/Mere/CMakeLists.txt",
                         "scenes/Mere/Mere.lux"}
            self.assertEqual(build_issues(root, set(), untracked), [
                "Untracked build input: scenes/Mere/CMakeLists.txt",
                "Untracked build input: scenes/Mere/Mere.lux",
                "Untracked build input: scenes/Mere/SceneLayer.cpp",
            ])

    def test_required_scene_paths(self):
        required = {"Forge_gpu_visibility", "Forge_diagnostics", "Forge_object_motion",
                    "Forge_scene_descriptors", "Forge_taa_quality", "Forge_postfx",
                    "Forge_nvidia_dlss", "Forge_ray_traced_lighting", "Forge_virtual_shadow_map",
                    "Editor_gltf_player", "SampleFrontierCounty_smoke", "Engine_render_lifetime",
                    "Engine_hdr", "Engine_shadows", "Engine_longrun", "SampleAsterRidge_winter",
                    "SampleHaeundae_capture", "SampleLakesideOcean_showcase_smoke",
                    "Editor_astral_mere", "Runtime_astral_mere", "Runtime_quality_gpu"}
        self.assertFalse(required - GPU_CASES)

    def test_incomplete_gpu_run(self):
        with TemporaryDirectory() as tmp:
            report = Path(tmp) / "ctest.xml"
            for child in ("<skipped/>", "<failure/>", "<error/>"):
                report.write_text(f'<testsuite><testcase name="A">{child}</testcase></testsuite>')
                self.assertTrue(gpu_issues(report, {"A"}))
            report.write_text('<testsuite><testcase name="A"/></testsuite>')
            self.assertTrue(gpu_issues(report, {"A", "B"}))
            self.assertEqual(gpu_issues(report, {"A"}), [])

    def test_conflicting_gpu_result(self):
        with TemporaryDirectory() as tmp:
            report = Path(tmp) / "ctest.xml"
            report.write_text('<testsuite><testcase name="A"/><testcase name="A">'
                              '<failure/></testcase></testsuite>')
            self.assertTrue(gpu_issues(report, {"A"}))
