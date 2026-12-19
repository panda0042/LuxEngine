"""Check the Northlight default scene and the moving beacon camera."""

from pathlib import Path
import subprocess
import sys
import tempfile


def check(exe):
    usage = subprocess.check_output([exe, '--help'], cwd=exe.parent, timeout=10)
    if b'--swimmer' in usage or b'.fbx' in usage:
        raise RuntimeError('The standalone cape must not expose a legacy model loader')
    with tempfile.TemporaryDirectory() as temp:
        def capture(name, *args, rt='off'):
            path = Path(temp) / (name + '.ppm')
            run = subprocess.run([exe, '--size', '960x540', '--rt', rt, '--dlss', 'off',
                                  '--tick', '180', '--capture', path, *args], cwd=exe.parent,
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
            return run, path

        bad, path = capture('invalid', '--view', 'beacon', '--swimmer', 'missing.fbx')
        if bad.returncode != 2 or path.exists():
            raise RuntimeError('Beacon must reject swimmer input before creating output')
        bad, path = capture('bad-weather', '--weather', 'unknown')
        if bad.returncode != 2 or path.exists():
            raise RuntimeError('Unknown weather must not create output')
        lit, path = capture('lighting', rt='on')
        if lit.returncode or not path.is_file():
            raise RuntimeError(f'Lighting capture failed: {lit.stdout!r}')
        if (sys.platform == 'win32' and b'ray-traced passes 1' in lit.stdout and
                b'denoiser 1 | GI 1' not in lit.stdout):
            raise RuntimeError(f'Missing D3D12 indirect lighting history: {lit.stdout!r}')
        images = []
        for name, args in [('default', []), ('orbit', ['--view', 'beacon']),
                           ('squall', ['--weather', 'squall'])]:
            run, path = capture(name, *args)
            if run.returncode or b'Northlight' not in run.stdout or b'showcase 1' not in run.stdout:
                raise RuntimeError(f'Expected Northlight coast: {run.stdout!r}')
            header = b'P6\n960 540\n255\n'
            data = path.read_bytes()
            pixels = data[len(header):]
            if not data.startswith(header) or len(pixels) != 960 * 540 * 3:
                raise RuntimeError('Incomplete Northlight frame')
            red = sum(r > 80 and r > 1.5 * g and r > 1.5 * b
                      for r, g, b in zip(pixels[0::3], pixels[1::3], pixels[2::3]))
            if name != 'squall' and red < 25:
                raise RuntimeError(f'{name}: missing red lighthouse bands ({red} pixels)')
            images.append(pixels)
        for image in images[1:]:
            if sum(abs(a - b) > 20 for a, b in zip(images[0], image)) < len(image) // 8:
                raise RuntimeError('Beacon or squall did not change the default view')


if __name__ == '__main__':
    check(Path(sys.argv[1]).resolve(strict=True))
