"""Check fixed 1920x1080 showcase captures, without third-party image libraries."""

import argparse
from pathlib import Path


def patch(path, box):
    with path.open('rb') as image:
        if image.readline().strip() != b'P6' or image.readline().split() != [b'1920', b'1080']:
            raise ValueError(f'{path}: expected 1920x1080 P6')
        if image.readline().strip() != b'255':
            raise ValueError(f'{path}: expected 8-bit channels')
        data = image.read()
    if len(data) != 1920 * 1080 * 3:
        raise ValueError(f'{path}: incomplete capture')
    x0, y0, x1, y1 = box
    return [tuple(data[i:i + 3]) for y in range(y0, y1)
            for i in range(3 * (1920 * y + x0), 3 * (1920 * y + x1), 3)]


def ripple_contrast(pixels, width):
    differences = [abs(rgb[1] - pixels[i + 6][1]) for i, rgb in enumerate(pixels)
                   if i % width < width - 6]
    return sum(differences) / len(differences)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('breaker', type=Path, help='breakers, tick 80')
    parser.add_argument('wash', type=Path, help='breakers, tick 180')
    parser.add_argument('shallows', type=Path, help='shallows, tick 190')
    args = parser.parse_args()
    rock = patch(args.breaker, (380, 455, 435, 483))
    dark = sum(max(rgb) < 85 for rgb in rock) / len(rock)
    print(f'Shadowed rock: {dark:.3%}')
    if dark < .50:
        raise SystemExit('Missing dark rock texture')
    lip = patch(args.breaker, (820, 460, 1590, 650))
    wash = patch(args.wash, (100, 725, 880, 1030))
    shallow = patch(args.shallows, (310, 550, 1440, 815))
    white = sum(min(rgb) > 150 for rgb in lip) / len(lip)
    streaks = sum(min(rgb) > 94 for rgb in wash) / len(wash)
    ripple = ripple_contrast(shallow, 1440 - 310)
    near = ripple_contrast(patch(args.shallows, (480, 730, 1510, 1010)), 1510 - 480)
    print(f'Near whitecap green delta: {near:.3f}')
    print(f'Light crest: {white:.3%}, wash: {streaks:.3%}, shallow green delta: {ripple:.3f}')
    if not .01 < white < .70:
        raise SystemExit('Crest lacks highlights or has lost clear water')
    if not .05 < streaks < .6:
        raise SystemExit('Missing or solid shore wash')
    if not 1.25 < ripple < 12:
        raise SystemExit('Shallows are flat or too noisy')
    if not 2 < near < 14:
        raise SystemExit('Near whitecaps lack fine structure or are too noisy')


if __name__ == '__main__':
    main()
