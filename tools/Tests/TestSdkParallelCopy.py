"""Build parallel consumers against an installed SDK using a shared output folder."""

from pathlib import Path
import subprocess
import sys
import tempfile


PROJECT = '''cmake_minimum_required(VERSION 3.24)
project(SharedOutput LANGUAGES CXX)
find_package(LuxEngine CONFIG REQUIRED)
foreach(i RANGE 1 6)
    add_executable(view${i} main.cpp)
    set_target_properties(view${i} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/shared")
    lux_copy_runtime(view${i})
endforeach()
'''


def verify(sdk: Path) -> None:
    folders = {'shaders': '.', 'managed': 'managed', 'models': 'Resources/Models'}
    if sys.platform == 'win32':
        folders['licenses'] = 'licenses'
    files = {}
    repair = []
    for name, destination in folders.items():
        folder = sdk / 'share/LuxEngine' / name
        sources = sorted(p for p in folder.rglob('*') if p.is_file())
        if not sources:
            raise RuntimeError(f'Expected installed files in {folder}')
        for src in sources:
            files[Path(destination) / src.relative_to(folder)] = src
        sample = folder / 'LuxEngine.ScriptCore.dll' if name == 'managed' else sources[0]
        repair.append(Path(destination) / sample.relative_to(folder))
    flags = subprocess.CREATE_NO_WINDOW if sys.platform == 'win32' else 0
    with tempfile.TemporaryDirectory(prefix='Lux 공유 프로젝트 ') as temp:
        root = Path(temp)
        build = root / 'build'
        output = build / 'shared'
        (root / 'CMakeLists.txt').write_text(PROJECT, encoding='utf-8')
        (root / 'main.cpp').write_text('int main() {}\n', encoding='utf-8')
        subprocess.run(['cmake', '-S', root, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
                        f'-DLuxEngine_DIR={sdk.as_posix()}/lib/cmake/LuxEngine'], check=True)
        output.mkdir(exist_ok=True)
        unrelated = output / 'save.dat'
        unrelated.write_bytes(b'preserve')
        command = ['cmake', '--build', build, '--parallel', '8']
        blocked = output / 'managed'
        blocked.write_bytes(b'occupied')
        result = subprocess.run(command, capture_output=True, creationflags=flags)
        if result.returncode == 0 or blocked.read_bytes() != b'occupied' or unrelated.read_bytes() != b'preserve':
            raise RuntimeError('Expected rejection of an occupied runtime directory without data loss')
        preserved = blocked.rename(output / 'preserved.dat')

        def build_and_check():
            subprocess.run(command, check=True, creationflags=flags)
            if unrelated.read_bytes() != b'preserve' or preserved.read_bytes() != b'occupied':
                raise RuntimeError('Changed unrelated output')
            mismatches = [str(rel) for rel, src in files.items()
                          if not (output / rel).is_file() or src.read_bytes() != (output / rel).read_bytes()]
            if mismatches:
                raise RuntimeError(f'Runtime files missing or changed: {mismatches}')
            suffix = '.exe' if sys.platform == 'win32' else ''
            return [(output / f'view{i}{suffix}').stat().st_mtime_ns for i in range(1, 7)]

        linked = build_and_check()
        if build_and_check() != linked:
            raise RuntimeError('Unchanged build relinked consumers')
        for relative in repair:
            (output / relative).unlink()
        if build_and_check() != linked:
            raise RuntimeError('Runtime repair relinked consumers')
        print(f'Parallel install and repair verified: {len(files)} files, 6 consumers')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('TestSdkParallelCopy.py <installed SDK prefix>')
    verify(Path(sys.argv[1]).resolve())
