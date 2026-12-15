"""Measure the strongest sustained color edge across the near face of the wave in --view west."""

import statistics
import subprocess
import tempfile
import sys
from pathlib import Path


def measure(path):
    with Path(path).open("rb") as stream:
        if stream.readline().strip() != b"P6":
            raise ValueError("expected a P6 capture")
        width, height = map(int, stream.readline().split())
        if stream.readline().strip() != b"255" or (width, height) != (1920, 1080):
            raise ValueError("expected 1920 x 1080 and 8-bit channels")
        pixels = stream.read()
    if len(pixels) != width * height * 3:
        raise ValueError("incomplete capture")
    gradients = []
    for x in range(int(.15 * width), int(.283 * width)):
        samples = []
        for y in range(int(.66 * height), int(.682 * height)):
            i = 3 * (y * width + x)
            samples.append(((pixels[i] - pixels[i + 15]) +
                            (pixels[i + 1] - pixels[i + 16])) * .5)
        gradients.append(abs(statistics.mean(samples)))
    return max(gradients)


def check(executable):
    with tempfile.TemporaryDirectory() as root:
        target = Path(root) / "west.ppm"
        saved = b"existing user data"
        target.write_bytes(saved)
        cmd = [executable, "--view", "west", "--size", "1920x1080", "--capture", str(target)]
        for attempt in (cmd, [executable, "--sequence", root, "--frames", "2"]):
            if subprocess.run(attempt, check=False).returncode == 0:
                raise RuntimeError("accepted non-empty output")
            if target.read_bytes() != saved or list(Path(root).iterdir()) != [target]:
                raise RuntimeError("changed existing capture after rejection")
        target.rename(Path(root) / "preserved")
        subprocess.run(cmd, check=True)
        if (Path(root) / "preserved").read_bytes() != saved or len(list(Path(root).iterdir())) != 2:
            raise RuntimeError("retry changed unrelated output or left temporary files")
        return measure(target)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--test":
        value = check(sys.argv[2])
    elif len(sys.argv) == 2:
        value = measure(sys.argv[1])
    else:
        raise SystemExit("CheckRefraction.py west.ppm | --test SampleHaeundae")
    print(f"coherent color step across five pixels = {value:.2f} / 255")
    raise SystemExit(int(value > 22))
