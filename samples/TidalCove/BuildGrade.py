import argparse
import itertools
from pathlib import Path


def ramp(lo: float, hi: float, value: float) -> float:
    t = min(1., max(0., (value - lo) / (hi - lo)))
    return t * t * (3. - 2. * t)


def grade(r: float, g: float, b: float, dusk: bool) -> tuple[float, ...]:
    y = .2126 * r + .7152 * g + .0722 * b
    ocean = ramp(.015, .23, min(g, b) - r)
    green = ramp(.015, .18, g - b) * ramp(.025, .23, g - r)
    sunset = ramp(.04, .45, r - b)
    mids = 4 * y * (1 - y)
    if dusk:
        r += .085 * green + .06 * ocean
        g -= .139 * green + .072 * ocean
        b += .077 * green + .031 * ocean
        b -= .048 * sunset * mids
        g += .022 * sunset * mids
    else:
        r -= .043 * ocean * mids
        b += .043 * green + .013 * ocean
        g += (.031 * ocean - .043 * green) * mids
    glare = ramp(.71, .99, y)
    saturation = 1 - (.29 if dusk else .44) * glare
    neutral = .2126 * r + .7152 * g + .0722 * b
    colors = (neutral + (c - neutral) * saturation for c in (r, g, b))
    return tuple(min(1., max(0., c + .036 * mids * (2 * y - 1))) for c in colors)


def table(dusk: bool) -> str:
    size = 17
    lines = [f"LUT_3D_SIZE {size}"]
    steps = [i / (size - 1) for i in range(size)]
    for b, g, r in itertools.product(steps, repeat=3):
        lines.append(" ".join(f"{x:.6f}" for x in grade(r, g, b, dusk)))
    return "\n".join(lines) + "\n"


def main() -> None:
    parser = argparse.ArgumentParser(description="해안의 낮과 노을에 쓰는 디스플레이 색 변환표")
    parser.add_argument("folder", type=Path)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    for dusk, name in enumerate(("Daylight.cube", "Sunset.cube")):
        file = args.folder / name
        data = table(bool(dusk))
        if args.check:
            if file.read_text(encoding="ascii") != data:
                raise ValueError(f"색 변환표 불일치 {name}")
        else:
            with file.open("x", encoding="ascii", newline="\n") as stream:
                stream.write(data)


if __name__ == "__main__":
    main()
