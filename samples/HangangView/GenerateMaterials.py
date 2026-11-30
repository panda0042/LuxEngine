import math
from pathlib import Path
import random
import struct
import sys
import zlib


def noise_field(width, height, random_source):
    grid = [random_source.random() for _ in range(width * height)]

    def sample(u, v):
        x, y = u * width, v * height
        ix, iy = math.floor(x), math.floor(y)
        tx, ty = x - ix, y - iy
        tx, ty = tx * tx * (3 - 2 * tx), ty * ty * (3 - 2 * ty)
        left, right = ix % width, (ix + 1) % width
        top, bottom = iy % height * width, (iy + 1) % height * width
        a = grid[top + left] + tx * (grid[top + right] - grid[top + left])
        b = grid[bottom + left] + tx * (grid[bottom + right] - grid[bottom + left])
        return a + ty * (b - a)

    return sample


def byte(value):
    return round(min(1.0, max(0.0, value)) * 255.0)


def write_png(path, width, height, channels, pixels):
    def chunk(tag, data):
        payload = tag + data
        return struct.pack('>I', len(data)) + payload + struct.pack('>I', zlib.crc32(payload))

    stride = width * channels
    rows = b''.join(b'\0' + pixels[i:i + stride] for i in range(0, len(pixels), stride))
    header = struct.pack('>IIBBBBB', width, height, 8, 2 if channels == 3 else 0, 0, 0, 0)
    temporary = path.with_suffix('.tmp')
    temporary.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) +
                          chunk(b'IDAT', zlib.compress(rows, level=6)) + chunk(b'IEND', b''))
    temporary.replace(path)


def write_material(directory, name, width, height, surface, strength):
    albedo, roughness, relief = bytearray(), bytearray(), []
    for y in range(height):
        for x in range(width):
            color, rough, depth = surface((x + .5) / width, (y + .5) / height)
            albedo.extend(map(byte, color))
            roughness.append(byte(rough))
            relief.append(depth)

    normal = bytearray()
    for y in range(height):
        top, bottom = (y - 1) % height * width, (y + 1) % height * width
        for x in range(width):
            row = y * width
            dx = (relief[row + (x - 1) % width] - relief[row + (x + 1) % width]) * strength
            dy = (relief[top + x] - relief[bottom + x]) * strength
            inverse_length = 1.0 / math.sqrt(dx * dx + dy * dy + 1.0)
            normal.extend((byte(dx * inverse_length * .5 + .5),
                           byte(dy * inverse_length * .5 + .5),
                           byte(inverse_length * .5 + .5)))

    write_png(directory / (name + '-albedo.png'), width, height, 3, albedo)
    write_png(directory / (name + '-normal.png'), width, height, 3, normal)
    write_png(directory / (name + '-roughness.png'), width, height, 1, roughness)


def write_concrete(directory):
    source = random.Random(2499)
    cloud = noise_field(6, 6, source)
    streak = noise_field(15, 4, source)
    chips = noise_field(61, 61, source)
    grain = noise_field(167, 167, source)

    def surface(u, v):
        large, stain, chip, fine = cloud(u, v), streak(u, v), chips(u, v), grain(u, v)
        pore = max(0.0, (fine - .72) / .28)
        tone = .75 + .112 * (large - .5) + .06 * (stain - .5) + .096 * (chip - .5) - .076 * pore
        color = (tone * 1.02, tone, tone * .969)
        rough = .89 + .075 * fine + .035 * pore
        depth = .15 * large + .33 * chip + .38 * fine - .30 * pore
        return color, rough, depth

    write_material(directory, 'concrete', 512, 512, surface, 1.25)


def write_wood(directory):
    source = random.Random(23917)
    tone_field = noise_field(9, 11, source)
    warp = noise_field(7, 8, source)
    fiber = noise_field(15, 103, source)
    fine_fiber = noise_field(48, 117, source)

    def surface(u, v):
        bend = .085 * (warp(u, v) - .5)
        dark = 0.0
        for center_u, center_v in ((.27, .33), (.76, .71)):
            dx = ((u - center_u + .5) % 1 - .5) * 3.5
            dy = (v - center_v + .5) % 1 - .5
            radius = dx * dx + dy * dy
            bend += .095 * math.exp(-radius * 34)
            dark += .09 * math.exp(-radius * 270)
        band = .5 + .5 * math.sin(math.tau * (v + bend) * 11)
        heart = tone_field(u, v)
        pore = fiber(u, v + bend)
        fine = fine_fiber(u, v + bend)
        groove = max(0.0, (pore - .59) / .41)
        tone = .672 + .15 * (heart - .5) + .05 * (band - .5) - .09 * groove - dark
        color = (tone, tone * .71 + .015 * fine, tone * .466 + .018 * fine)
        rough = .80 + .12 * fine + .08 * groove
        depth = .24 * band + .3 * pore + .22 * fine - .22 * groove
        return color, rough, depth

    write_material(directory, 'wood', 768, 160, surface, 1.55)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('GenerateMaterials.py OUTPUT_DIRECTORY')
    output = Path(sys.argv[1])
    output.mkdir(parents=True, exist_ok=True)
    write_concrete(output)
    write_wood(output)
