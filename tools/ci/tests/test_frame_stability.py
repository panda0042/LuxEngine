import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import CompareFrameStability as pacing


class FrameStabilityTests(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.log = Path(folder.name) / "fixture.log"
        self.record = ("1280x720 | 240 GPU frames | 60 frames/s | DLSS passes 0 | "
                       "ray-traced passes 0 | present ms p95 17 p99 19")

    def test_cinematic_uses_common_metrics_and_identical_settings(self):
        def run(command, **kwargs):
            self.assertIn("--cinematic", command)
            self.assertNotIn("--showcase", command)
            kwargs["stdout"].write(self.record.encode())

        with patch.object(pacing.subprocess, "run", side_effect=run):
            result = pacing.measure(Path("demo"), self.log, cinematic=True)
        self.assertEqual(result, {"fps": 60, "present_p95_ms": 17, "present_p99_ms": 19})

    def test_showcase_requires_wait_counters(self):
        self.log.write_text(self.record)
        with self.assertRaises(ValueError):
            pacing.read_metrics(self.log)

    def test_rejects_incompatible_runs(self):
        for bad in ("1240 GPU frames", "239 GPU frames"):
            self.log.write_text(self.record.replace("240 GPU frames", bad))
            with self.assertRaises(ValueError):
                pacing.read_metrics(self.log, cinematic=True)
