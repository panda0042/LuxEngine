from math import cos, exp, floor, pi, sin, sqrt
from pathlib import Path
from random import Random
from struct import pack
from zlib import compress, crc32
import hashlib
import json

SIZE = 512
ASSETS = Path(__file__).resolve().parents[1] / "Assets" / "AsterRidge"


def lattice(period, seed):
    rng = Random(seed)
    grid = [[rng.random() for _ in range(period)] for _ in range(period)]

    def sample(u, v):
        x, y = u * period, v * period
        a, b = floor(x), floor(y)
        s, t = x - a, y - b
        s, t = s * s * (3 - 2 * s), t * t * (3 - 2 * t)
        lo = grid[b % period]
        hi = grid[(b + 1) % period]
        left, right = a % period, (a + 1) % period
        return (lo[left] * (1 - s) + lo[right] * s) * (1 - t) + (
            hi[left] * (1 - s) + hi[right] * s
        ) * t

    return sample


def png(name, rows, rgb=True):
    def chunk(kind, data):
        body = kind + data
        return pack(">I", len(data)) + body + pack(">I", crc32(body))

    header = pack(">IIBBBBB", SIZE, SIZE, 8, 2 if rgb else 0, 0, 0, 0)
    pixels = bytes().join(b"\0" + row for row in rows)
    (ASSETS / name).write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", compress(pixels, 9))
        + chunk(b"IEND", b"")
    )


def bake_ice():
    cracks, layers, grain, warp = [lattice(period, seed) for period, seed in
                                   [(9, 284), (37, 783), (173, 30), (4, 230)]]
    height = []
    color, roughness = [], []
    for y in range(SIZE):
        v = y / SIZE
        rgb, r = bytearray(), bytearray()
        for x in range(SIZE):
            u = x / SIZE
            fine = grain(u, v)
            offset = warp(u, v) - .5
            s = u + .09 * offset + .012 * layers(u, v)
            t = v + .031 * offset + .002 * fine
            vein = abs(cracks(s, t) - .52)
            fissure = exp(-vein * 85)
            frost = exp(-vein * 15) * (1 - fissure)
            band = layers(s, t) * .6 + .4 * layers(2 * s, 6 * t)
            cloud = .3 * offset + .6 * (band - .5) + .1 * (fine - .5)
            ice = .74 + cloud * .64 + .20 * frost - .31 * fissure
            rgb.extend(min(255, max(0, round(255 * c)))
                       for c in (ice, .39 + ice * .68, .63 + ice * .42))
            r.append(round(115 + 80 * band + 36 * frost))
            height.append(.14 * band + .028 * fine + .28 * offset - .13 * fissure)
        color.append(bytes(rgb))
        roughness.append(bytes(r))

    def at(x, y):
        return height[(y % SIZE) * SIZE + x % SIZE]

    normal = []
    for y in range(SIZE):
        n = bytearray()
        for x in range(SIZE):
            dx = (at(x - 1, y) - at(x + 1, y)) * 2.2
            dy = (at(x, y - 1) - at(x, y + 1)) * 2.2
            length = sqrt(dx * dx + dy * dy + 1)
            n.extend(round(127.5 * (1 + value / length)) for value in (dx, dy, 1))
        normal.append(bytes(n))
    png("ice-albedo.png", color)
    png("ice-normal.png", normal)
    png("ice-roughness.png", roughness, rgb=False)


def bake():
    fine, grains, drift = lattice(113, 711), lattice(24, 805), lattice(7, 923)
    height, density = [], []
    for y in range(SIZE):
        for x in range(SIZE):
            u, v = x / SIZE, y / SIZE
            patch = drift(u, v)
            grain = fine(u, v)
            wind = cos(2 * pi * (8 * u + 19 * v + .9 * drift(v, u)))
            height.append(.26 * patch + .14 * wind + .23 * grains(u, v) + .08 * grain)
            density.append(.44 * grains(u, v) + .28 * grain + .28 * patch)

    def surface(i, j):
        return height[(j % SIZE) * SIZE + (i % SIZE)]

    color, normal, roughness = [], [], []
    for y in range(SIZE):
        rgb, n, r = bytearray(), bytearray(), bytearray()
        for x in range(SIZE):
            d = density[y * SIZE + x]
            lum = round(229 + 21 * d)
            rgb.extend((lum - 3, lum, lum + 3))
            dx = (surface(x - 1, y) - surface(x + 1, y)) * 1.35
            dy = (surface(x, y - 1) - surface(x, y + 1)) * 1.35
            length = sqrt(dx * dx + dy * dy + 1)
            n.extend(round(127.5 * (1 + value / length)) for value in (dx, dy, 1))
            r.append(round(184 + d * 54))
        color.append(bytes(rgb))
        normal.append(bytes(n))
        roughness.append(bytes(r))

    ASSETS.mkdir(parents=True, exist_ok=True)
    png("snow-albedo.png", color)
    png("snow-normal.png", normal)
    png("snow-roughness.png", roughness, rgb=False)
    bake_ice()
    names = [f"{material}-{kind}.png" for material in ("snow", "ice")
             for kind in ("albedo", "normal", "roughness")]
    manifest = {
        "name": "AsterRidge",
        "source": "samples/AsterRidge/BakeSnow.py",
        "method": "Deterministic procedural snow and glacier ice color, tangent-space normal and linear roughness",
        "files": [
            {"path": name, "sha256": hashlib.sha256((ASSETS / name).read_bytes()).hexdigest()}
            for name in names
        ],
    }
    (ASSETS / "source-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n",
                                                 encoding="utf-8")


if __name__ == "__main__":
    bake()
