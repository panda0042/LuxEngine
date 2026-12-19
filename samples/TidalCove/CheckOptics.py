import subprocess
import sys
import tempfile
from pathlib import Path


def pixels(path):
    with path.open("rb") as stream:
        if (stream.readline().strip(), stream.readline().split(), stream.readline().strip()) != (
            b"P6", [b"1280", b"720"], b"255"
        ):
            raise ValueError("Unexpected capture format")
        data = stream.read()
    if len(data) != 1280 * 720 * 3:
        raise ValueError("Incomplete capture")
    return data


def check_horizon(data):
    def mean_red(y):
        start = (y * 1280 + 60) * 3
        return sum(data[start:start + 430 * 3:3]) / 430

    ridge = max(mean_red(y) for y in range(280, 335))
    base = max(mean_red(245), mean_red(378))
    print(f"underwater horizon red overshoot = {ridge - base:.2f}")
    if ridge - base > 8 or sum(data[1::3]) / (1280 * 720) < 35:
        raise ValueError("Bright band or missing light below the surface")


def check_crossing(data):
    area = data[280 * 3840:380 * 3840]
    excess = (sum(area[0::3]) - sum(area[2::3])) / (1280 * 100)
    print(f"waterline distant red minus blue = {excess:.2f}")
    if excess > -8:
        raise ValueError("Dry distant seabed when the near plane crosses the water")


def check_halo(data):
    core = [i for i, value in enumerate(data[:360 * 3840:3]) if value >= 250]
    if not core:
        raise ValueError("Missing solar disc")
    x = [i % 1280 for i in core]
    y = [i // 1280 for i in core]
    w, h = max(x) - min(x) + 1, max(y) - min(y) + 1
    glow = sum(1 for value in data[:360 * 3840:3] if 200 <= value < 244)
    print(f"solar core = {w} x {h}, halo pixels = {glow}")
    if not (3 <= min(w, h) and max(w, h) < 32 and abs(w - h) < 5 and glow > 600):
        raise ValueError("Clipped or missing solar halo")


def check_foam_history(still, sequence):
    first, last = 270 * 3840, 360 * 3840
    error = sum(abs(x - y) > 30 for x, y in zip(still[first:last], sequence[first:last]))
    ratio = error / (last - first)
    print(f"large foam history differences = {ratio:.4f}")
    if ratio > .06:
        raise ValueError("Foam depends on whether earlier frames were rendered")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        command = [sys.argv[1], "--size", "1280", "720"]

        def capture(name, seconds, *options):
            target = root / (name + ".ppm")
            subprocess.run(command + [*options, "--time", seconds, "--capture", str(target)],
                           check=True)
            return pixels(target)

        check_horizon(capture("submerged", "31.6"))
        check_crossing(capture("crossing", "26.9"))
        check_halo(capture("halo", "37.9"))
        foam = capture("swash", "1.5", "--foam")
        frames = root / "sequence"
        subprocess.run(command + ["--foam", "--sequence", str(frames), "--frames", "46"],
                       check=True)
        check_foam_history(foam, pixels(frames / "0045.ppm"))
