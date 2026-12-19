from pathlib import Path
import subprocess
import sys
import tempfile


def verify(cmake, build, runtime, config):
    manifest = (build / "LuxSampleContent.txt").read_text(encoding="utf-8").splitlines()
    required = {
        "scenes/AstralMere.lux",
        "scenes/TidalCove.lux",
        "scenes/TidalCoveGrains.lux",
        "scenes/TidalCoveField.lux",
        "scenes/TidalCoveOcean.lux",
        "assets/HaeundaeSky/kloofendal_48d_partly_cloudy_puresky_4k.hdr",
        "assets/TropicalCoast/Rock07/rock_07.bin",
        "assets/LakesideOcean/wasteland_clouds_puresky_4k.hdr",
        "assets/FrontierVegetation/norway-spruce/model.fbx",
        "assets/LakesideSunrise/lakeside_sunrise_water.hdr",
        "assets/TropicalCoast/BeachSand/normal.jpg",
        "assets/LakesideOcean/coastal-capillary.png",
    }
    if not required.issubset(manifest):
        raise RuntimeError(f"Missing sample content entries: {sorted(required.difference(manifest))}")
    paths = {name.casefold() for name in manifest}
    if len(paths) != len(manifest):
        raise RuntimeError("Duplicate sample content entries")

    with tempfile.TemporaryDirectory(prefix="Lux sample install ") as directory:
        root = Path(directory)
        command = [cmake, "--install", build, "--prefix", root, "--component", "LuxSampleContent"]
        if config:
            command.extend(("--config", config))
        subprocess.run(command, check=True)
        installed = root / "bin"
        actual = {path.relative_to(installed).as_posix() for path in installed.rglob("*")
                  if path.is_file()}
        if actual != set(manifest):
            raise RuntimeError(f"Install contents differ from manifest: {sorted(actual ^ set(manifest))}")
        for name in manifest:
            data = (installed / name).read_bytes()
            if not data or data != (runtime / name).read_bytes():
                raise RuntimeError(f"Installed sample content differs from the build: {name}")


if __name__ == "__main__":
    cmake, build, runtime, config = sys.argv[1:]
    verify(cmake, Path(build), Path(runtime), config)
