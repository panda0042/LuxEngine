"""Verify capture collisions, partial sequences and a clean retry."""

import subprocess
import sys
import tempfile
from pathlib import Path


def check(executable):
    def run(*args):
        return subprocess.run([executable, '--beach', '--size', '640x360', '--tick', '0', *args],
                              cwd=executable.parent, check=False, timeout=90)

    with tempfile.TemporaryDirectory() as directory:
        capture = Path(directory) / 'still.ppm'
        sequence = Path(directory) / 'frames'
        sequence.mkdir()
        occupied = sequence / '0001.ppm'
        original = b'preserve prior work'
        capture.write_bytes(original)
        occupied.write_bytes(original)
        still = run('--capture', capture)
        frames = run('--sequence', sequence, '--frames', '2')
        if (still.returncode != 1 or frames.returncode != 2 or
                capture.read_bytes() != original or occupied.read_bytes() != original or
                set(Path(directory).iterdir()) != {capture, sequence} or
                list(sequence.iterdir()) != [occupied]):
            raise RuntimeError(f'Existing capture or sequence was not protected: '
                               f'still={still.returncode}, sequence={frames.returncode}')
        capture.unlink()
        occupied.unlink()
        run('--capture', capture).check_returncode()
        run('--sequence', sequence, '--frames', '2').check_returncode()
        if (set(Path(directory).iterdir()) != {capture, sequence} or
                sorted(sequence.iterdir()) != [sequence / '0000.ppm', occupied]):
            raise RuntimeError('Incomplete or duplicate sequence after retry')
        header = b'P6\n640 360\n255\n'
        for path in (capture, *sequence.iterdir()):
            data = path.read_bytes()
            if not data.startswith(header) or len(data) != len(header) + 640 * 360 * 3:
                raise RuntimeError(f'Incomplete capture: {path}')


if __name__ == '__main__':
    check(Path(sys.argv[1]).resolve(strict=True))
