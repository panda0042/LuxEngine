import re
import subprocess
import sys
import tempfile
from pathlib import Path


def load(path):
    with path.open("rb") as stream:
        if (stream.readline().strip(), stream.readline().split(), stream.readline().strip()) != (
            b"P6", [b"1280", b"720"], b"255"
        ):
            raise ValueError("Bad frame format")
        data = stream.read()
    if len(data) != 1280 * 720 * 3:
        raise ValueError("Truncated frame")
    return data


def patch(data):
    return b"".join(data[(1280 * y + 371) * 3 + 1:(1280 * y + 729) * 3:3]
                    for y in range(558, 710))


def sea(data):
    turquoise = white = samples = 0
    for y in range(190, 440, 2):
        for x in range(70, 1010, 2):
            i = (1280 * y + x) * 3
            r, g, b = data[i:i + 3]
            samples += 1
            turquoise += g - r > 25 and b - r > 25 and g > 75
            white += min(r, g, b) > 202 and max(r, g, b) - min(r, g, b) < 43
    return turquoise / samples, white / samples


def run(executable, root, mode, time, frames):
    folder = root / mode
    result = subprocess.run(
        [executable, "--" + mode, "--size", "1280", "720", "--time", str(time),
         "--sequence", str(folder), "--frames", str(frames)],
        check=True, stdout=subprocess.PIPE,
    )
    stats = {key: int(v) for key, v in re.findall(r"(\w+)=(\d+)", result.stdout.decode("utf-8"))}
    if stats["frames"] != frames or stats["errors"]:
        raise ValueError("Incomplete or invalid sequence")
    return folder, stats


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        app = sys.argv[1]
        ground, stats = run(app, root, "field", 1.5, 2)
        load(ground / "0001.ppm")
        print("sand geometry", stats)
        if not (stats["bed_grains"] >= 1_000_000 and stats["patches"] > stats["batches"] > 0
                and stats["instanced"] >= 500):
            raise ValueError("Missing dense ground or lost instancing")
        sand, _ = run(app, root, "sand", 2.64, 42)
        before, after = (patch(load(sand / f"{i:04d}.ppm")) for i in (6, 40))
        difference = sum(abs(x - y) for x, y in zip(before, after)) / len(before)
        print(f"dry patch change on pickup = {difference:.2f}")
        if difference > 8:
            raise ValueError("Dry sand moved during stone pickup")
        surf, _ = run(app, root, "ocean", 0, 91)
        coverage = [sea(load(surf / f"{i:04d}.ppm")) for i in (8, 39, 56, 74, 90)]
        print("turquoise water and foam area", coverage)
        blue, foam = zip(*coverage)
        if max(blue) < .20 or max(foam) < min(foam) + .045:
            raise ValueError("Missing transmission or breaking wave")
        bubbles, stats = run(app, root, "bubbles", 2.6, 8)
        if stats["foam_mm"] < 5 or stats["foam_mm"] > 45:
            raise ValueError("Foam depth outside the physical layer")
        if load(bubbles / "0000.ppm") == load(bubbles / "0007.ppm"):
            raise ValueError("Frozen bubble view")
