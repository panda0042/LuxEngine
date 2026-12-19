import subprocess
import sys
import tempfile
from pathlib import Path


def check(path):
    with path.open("rb") as stream:
        if stream.readline().strip() != b"P6" or stream.readline().split() != [b"1280", b"720"]:
            raise ValueError("Expected a 1280 x 720 PPM")
        if stream.readline().strip() != b"255":
            raise ValueError("Expected 8-bit color")
        pixels = stream.read()
    if len(pixels) != 1280 * 720 * 3:
        raise ValueError("Incomplete capture")

    ratios = []
    for y in range(600, 708):
        dx = dy = 0
        for row in range(y, y + 6):
            for x in range(427, 853):
                i = (1280 * row + x) * 3 + 1
                dx += abs(pixels[i] - pixels[i - 3])
                dy += abs(pixels[i] - pixels[i - 3840])
        ratios.append(dy / max(1, dx))
    print(f"minimum vertical/horizontal gradient ratio = {min(ratios):.3f}")
    if min(ratios) < 0.60:
        raise ValueError("Collapsed vertical detail at the refracted screen edge")
    floor = [pixels[(y * 1280 + x) * 3 + 1] for y in range(660, 715) for x in range(427, 853)]
    green = sum(floor) / len(floor)
    print(f"submerged sand mean green = {green:.1f}")
    if not 55 < green < 190:
        raise ValueError("Missing or overexposed submerged sand")
    rows = []
    for y in range(535, 672):
        strip = pixels[(1280 * y + 335) * 3 + 1:(1280 * y + 409) * 3 + 1:3]
        if sum(v < 96 for v in strip) >= 6:
            rows.append(y)
    groups = int(bool(rows)) + sum(b - a > 7 for a, b in zip(rows, rows[1:]))
    print(f"refracted pebble silhouettes = {groups}")
    if groups != 1:
        raise ValueError("Missing or doubled pebble near the refraction boundary")
    spikes = 0
    for x0, y0, x1, y1 in [(600, 335, 710, 425), (770, 365, 910, 461)]:
        for y in range(y0, y1):
            for x in range(x0, x1):
                i = (1280 * y + x) * 3 + 1
                if all(abs(pixels[i] - pixels[i + k]) > 15 for k in (-3, 3, -3840, 3840)):
                    spikes += 1
    print(f"isolated high-contrast taps near refracted geometry = {spikes}")
    if spikes > 12:
        raise ValueError("Unstable refraction at a depth discontinuity")
    if min(pixels[-3840:]) < 15:
        raise ValueError("Unexpected blank pixels on the last line of the seabed capture")


def foam_coverage(path):
    with path.open("rb") as stream:
        if (stream.readline().strip(), stream.readline().split(), stream.readline().strip()) != (
            b"P6", [b"640", b"360"], b"255"
        ):
            raise ValueError("Unexpected foam capture format")
        pixels = stream.read()
    if len(pixels) != 640 * 360 * 3:
        raise ValueError("Incomplete foam capture")
    count = 0
    for y in range(120, 330):
        for x in range(50, 327):
            i = (y * 640 + x) * 3
            rgb = pixels[i:i + 3]
            count += min(rgb) > 183 and max(rgb) - min(rgb) < 32
    return count / (210 * 277)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        target = Path(directory) / "edge.ppm"
        subprocess.run([sys.argv[1], "--size", "1280", "720", "--time", "25",
                        "--capture", str(target)], check=True)
        check(target)
        frames = Path(directory) / "foam"
        command = [sys.argv[1], "--foam", "--size", "640", "360",
                   "--sequence", str(frames), "--frames"]
        for invalid in ("0", "1.5", "1165"):
            if subprocess.run(command + [invalid]).returncode == 0 or frames.exists():
                raise ValueError("Invalid frame count created output")
        subprocess.run(command + ["129"], check=True)
        first = frames / "0000.ppm"
        if sorted(frames.iterdir()) != [frames / f"{i:04d}.ppm" for i in range(129)]:
            raise ValueError("Unexpected sequence length")
        surface = (frames / "0045.ppm").read_bytes()[-640 * 360 * 3:]
        band = [surface[3 * (640 * y + x) + 1] for y in range(34, 49) for x in range(12, 206)]
        print(f"offshore water mean green = {sum(band) / len(band):.2f}")
        if sum(band) / len(band) < 65:
            raise ValueError("Offshore vertices were collapsed onto the sand bed")
        low, high, retreat = [foam_coverage(frames / f"{i:04d}.ppm") for i in (45, 93, 128)]
        print(f"foam coverage at low, rising and retreating water = {low:.3f}, {high:.3f}, {retreat:.3f}")
        if high < max(low, retreat) + .12 or high > .87 or min(low, retreat) < .002:
            raise ValueError("Missing wave front, uniform sheet or lost residual foam")
        original = first.read_bytes()
        if subprocess.run(command + ["1"]).returncode == 0 or first.read_bytes() != original:
            raise ValueError("Existing frames must be preserved")
