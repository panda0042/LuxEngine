from pathlib import Path
import subprocess
import sys
import tempfile


def compare(first: Path, second: Path) -> None:
    header = b"P6\n1920 1080\n255\n"
    images = []
    for path in (first, second):
        data = path.read_bytes()
        if not data.startswith(header) or len(data) != len(header) + 1920 * 1080 * 3:
            raise ValueError("잘못된 촬영 파일")
        images.append(data[len(header):])
    total = large = 0
    for a, b in zip(*images):
        difference = abs(a - b)
        total += difference
        large += difference > 5
    mean = total / len(images[0])
    ratio = large / len(images[0])
    print(f"반복 캡처 평균 절대 차이 {mean:.6f}, 5단계 초과 비율 {ratio:.6%}")
    if mean > .10 or ratio > .001:
        raise ValueError("같은 시점의 반복 촬영 편차가 큽니다.")


if __name__ == "__main__":
    if len(sys.argv) == 3:
        compare(Path(sys.argv[1]), Path(sys.argv[2]))
    else:
        with tempfile.TemporaryDirectory() as folder:
            files = [Path(folder) / f"{i}.ppm" for i in range(2)]
            for file in files:
                subprocess.run([sys.argv[1], "--ocean", "--time", "2.6", "--size",
                                "1920", "1080", "--capture", str(file)], check=True)
            compare(*files)
