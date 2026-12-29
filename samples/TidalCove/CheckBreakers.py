import subprocess
import sys
import tempfile
from pathlib import Path

from CheckSurf import load


def shoreline(folder: Path) -> None:
    differences = []
    for frame in range(8, 40):
        rgb = load(folder / f"{frame:04d}.ppm")
        rows = []
        for y in range(184, 198):
            start = (y * 1280 + 270) * 3 + 1
            rows.append(sum(rgb[start:start + 670 * 3:3]) / 670)
        differences.append(max(abs(a - b) for a, b in zip(rows, rows[1:])))
    mean = sum(differences) / len(differences)
    print(f"굴절 경계의 평균 최대 녹색 채널 단차 {mean:.3f}")
    if mean >= 5:
        raise ValueError("파도에 해저 경계가 가로줄로 나타납니다.")


def capture(app: str, path: Path, *args: str) -> None:
    subprocess.run([app, "--size", "1280", "720", *args, "--capture", str(path)], check=True)


def check_grade(app: str, root: Path) -> None:
    frames = []
    for name, args in (("plain", ["--plain-post"]), ("day", []), ("sunset", ["--sunset"])):
        path = root / (name + ".ppm")
        capture(app, path, "--ocean", "--time", "2.6", *args)
        frames.append(load(path))
    plain, day, sunset = frames
    difference = sum(abs(a - b) for a, b in zip(plain, day)) / len(day)
    if difference < 1.:
        raise ValueError("낮 후처리 전환이 적용되지 않았습니다.")
    for name, data in (("낮", day), ("노을", sunset)):
        sky = data[:1280 * 110 * 3]
        tint = (sum(sky[::3]) - sum(sky[2::3])) / (len(sky) // 3)
        clipped = sum(min(pixel) >= 254 for pixel in zip(data[::3], data[1::3], data[2::3]))
        print(f"{name} 하늘 적청 차이 {tint:.3f}, 흰색 포화 {clipped / (1280 * 720):.4%}")
        if clipped > 1280 * 720 * .015 or (tint > -3 if name == "낮" else tint < 12):
            raise ValueError("하늘 색상 또는 하이라이트 범위 오류")
    print(f"후처리 전환 평균 절대 차이 {difference:.3f}")


if __name__ == "__main__":
    app = sys.argv[1]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        folder = root / "spray"
        subprocess.run([app, "--bubbles", "--size", "1280", "720", "--time", "1.4",
                        "--sequence", str(folder), "--frames", "40"], check=True)
        shoreline(folder)
        check_grade(app, root)
