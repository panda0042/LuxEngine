import math
from pathlib import Path
import random
import sys


WIDTH = 2048
HEIGHT = 1024
GRID = 64
SUN_X, SUN_Y, SUN_Z = (-.721, .052, -.691)


def smooth(value):
    value = max(0.0, min(1.0, value))
    return value * value * (3.0 - 2.0 * value)


def make_noise():
    random_source = random.Random(251109)
    return [random_source.random() for _ in range(GRID * GRID)]


def noise(field, x, z):
    ix, iz = math.floor(x), math.floor(z)
    tx, tz = smooth(x - ix), smooth(z - iz)
    left, right = ix % GRID, (ix + 1) % GRID
    top, bottom = iz % GRID * GRID, (iz + 1) % GRID * GRID
    a = field[top + left] + tx * (field[top + right] - field[top + left])
    b = field[bottom + left] + tx * (field[bottom + right] - field[bottom + left])
    return a + tz * (b - a)


def radiance(field, x, y, z):
    alignment = x * SUN_X + y * SUN_Y + z * SUN_Z
    if y < 0:
        edge = math.exp(y * 16.0)
        twilight = math.exp(5.5 * (alignment - 1.0)) * edge
        return .011 + .088 * edge + .37 * twilight, .018 + .12 * edge + .13 * twilight, .031 + .19 * edge

    horizon = math.exp(-y * 6.4)
    twilight = math.exp(5.9 * (alignment - 1.0)) * math.exp(-abs(y - .044) * 9.0)
    afterglow = math.exp(3.0 * (alignment - 1.0)) * math.exp(-abs(y - .105) * 12.0)
    disk = 23.0 * math.exp(min(0.0, alignment - .99978) * 18000.0)
    red = .022 + .102 * horizon + .96 * twilight + .115 * afterglow + disk
    green = .051 + .164 * horizon + .34 * twilight + .045 * afterglow + .46 * disk
    blue = .169 + .187 * horizon + .060 * twilight + .053 * afterglow + .13 * disk

    height = .24 + y
    sx = (x * 1.05 + z * .49) / height + 7.6
    sz = (z * 1.22 - x * .24) / height - 4.9
    coarse = noise(field, sx, sz)
    shape = .57 * coarse + .27 * noise(field, sx * 2.03 + 9, sz * 2.03 - 5)
    shape += .12 * noise(field, sx * 4.11 - 11, sz * 4.11 + 6)
    shape += .04 * noise(field, sx * 8.19, sz * 8.19)
    coverage = smooth((shape - .49) / .20) * smooth((y + .013) / .09)
    warm = math.exp(3.8 * (alignment - 1.0)) * (.32 + .68 * horizon)
    edge = smooth((shape - .41) / .08) * (1.0 - smooth((shape - .51) / .19))
    silver = (.29 + .67 * edge) * warm
    cloud_red = .042 + .091 * horizon + .86 * silver
    cloud_green = .059 + .103 * horizon + .38 * silver
    cloud_blue = .119 + .134 * horizon + .205 * silver
    wisp_x, wisp_z = sx * .82 + sz * .28, sz * 2.9 - sx * .44
    wisps = .68 * noise(field, wisp_x + 19, wisp_z - 12)
    wisps += .22 * noise(field, wisp_x * 2.1, wisp_z * 1.8 + 8)
    wisps += .10 * noise(field, wisp_x * 4.2 - 12, wisp_z * 3.7)
    veil = smooth((wisps - .48) / .22) * smooth((y - .045) / .08) * math.exp(-y * 1.35)
    red += veil * (.020 + .085 * warm)
    green += veil * (.026 + .029 * warm)
    blue += veil * (.047 + .018 * warm)
    return (red + coverage * (cloud_red - red),
            green + coverage * (cloud_green - green),
            blue + coverage * (cloud_blue - blue))


def write_hdr(destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    field = make_noise()
    angles = [(column + .5) * math.tau / WIDTH - math.pi for column in range(WIDTH)]
    columns = [(math.cos(angle), math.sin(angle)) for angle in angles]
    temporary = destination.with_suffix('.hdr.tmp')
    with temporary.open('wb') as output:
        output.write(f'#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {HEIGHT} +X {WIDTH}\n'.encode('ascii'))
        for row in range(HEIGHT):
            polar = (row + .5) * math.pi / HEIGHT
            y, horizontal = math.cos(polar), math.sin(polar)
            channels = [bytearray(WIDTH) for _ in range(4)]
            for column, (cosine, sine) in enumerate(columns):
                rgb = radiance(field, horizontal * cosine, y, horizontal * sine)
                largest = max(rgb)
                fraction, exponent = math.frexp(largest)
                scale = 256.0 * fraction / largest
                for channel, value in zip(channels[:3], rgb):
                    channel[column] = min(255, int(value * scale))
                channels[3][column] = exponent + 128
            output.write(bytes((2, 2, WIDTH >> 8, WIDTH & 255)))
            for channel in channels:
                for start in range(0, WIDTH, 128):
                    block = channel[start:start + 128]
                    output.write(bytes((len(block),)))
                    output.write(block)
    temporary.replace(destination)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('GenerateBlueHour.py OUTPUT.hdr')
    write_hdr(Path(sys.argv[1]))
