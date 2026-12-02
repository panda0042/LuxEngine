import argparse
from pathlib import Path

import numpy as np
from PIL import Image


def bubble_coverage(size, rng):
    groups = size * size // 63
    centers = rng.uniform(0, size, (groups, 1, 2))
    clustered = centers + rng.triangular(-1, 0, 1, (groups, 6, 2)) * (5.8, 5.2)
    points = np.concatenate((clustered.reshape(-1, 2), rng.uniform(0, size, (groups, 2))))
    radius = .74 + 1.57 * rng.random(len(points)) ** 2
    width = radius * rng.uniform(.85, 1.35, len(points))
    height = radius * rng.uniform(.86, 1.26, len(points))
    tilt = rng.uniform(-.3, .3, len(points))
    strength = rng.uniform(.35, .84, len(points))
    centers = np.floor(points).astype(np.int32)
    opacity = np.zeros((size, size), dtype=np.float32)
    for dz in range(-4, 5):
        for dx in range(-4, 5):
            x, z = centers[:, 0] + dx, centers[:, 1] + dz
            v = (z + .5 - points[:, 1]) / height
            u = (x + .5 - points[:, 0]) / width + tilt * v
            body = np.maximum(0, 1 - u * u - v * v)
            keep = body > 0
            alpha = strength[keep] * body[keep] * (.56 + .44 * body[keep])
            np.add.at(opacity, (z[keep] % size, x[keep] % size), -np.log1p(-alpha))
    return np.rint(255 - 242 * np.exp(-opacity)).astype(np.uint8)


def bake(destination):
    size = 2048
    rng = np.random.default_rng(0x5EA704)
    x = np.fft.rfftfreq(size) * size
    z = np.fft.fftfreq(size)[:, None] * size
    radius = np.maximum(np.hypot(x, z), 1)
    spectrum = np.fft.rfft2(rng.standard_normal((size, size), dtype=np.float32))
    slopes = np.zeros((2, size, size), dtype=np.float32)
    for peak, spread, angle, rms in ((40, .45, .38, .205), (135, .43, 1.21, .16),
                                     (375, .35, -.74, .105)):
        direction = (np.cos(angle) * x + np.sin(angle) * z) / radius
        band = np.exp(-.5 * (np.log(radius / peak) / spread) ** 2)
        height = spectrum * band * (.28 + .72 * direction ** 2) / radius ** 2
        height[:, -1] = 0
        height[size // 2, :] = 0
        sx = np.fft.irfft2(1j * x * height, s=(size, size), axes=(0, 1))
        sz = np.fft.irfft2(1j * z * height, s=(size, size), axes=(0, 1))
        scale = rms / np.sqrt(np.mean(sx * sx + sz * sz))
        slopes[0] += (sx * scale).astype(np.float32)
        slopes[1] += (sz * scale).astype(np.float32)
    inverse_length = 1 / np.sqrt(1 + slopes[0] ** 2 + slopes[1] ** 2)
    rgba = np.empty((size, size, 4), dtype=np.uint8)
    for channel, component in enumerate((slopes[0], slopes[1], 1)):
        rgba[:, :, channel] = np.rint((component * inverse_length + 1) * 127.5).astype(np.uint8)
    rgba[:, :, 3] = bubble_coverage(size, rng)
    Image.fromarray(rgba).save(destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("destination", type=Path)
    bake(parser.parse_args().destination)
