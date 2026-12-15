import argparse
from pathlib import Path
import re
import subprocess
import sys
import xml.etree.ElementTree as ET


GPU_CASES = {
    "Engine_gpu", "Engine_scene_hierarchy_gpu", "Engine_multidevice",
    "Editor_picking2d_gpu", "Editor_picking3d_gpu", "Editor_game_view_gpu",
    "Runtime_gltf_gpu", "Runtime_scene_management_gpu", "Runtime_material_streaming_gpu",
    "Forge_drawing", "Forge_meshes", "Forge_material_textures", "Forge_scene_submission",
    "Forge_gpu_visibility", "Forge_diagnostics", "Forge_object_motion", "Editor_gltf_player",
}


def gpu_issues(path, required):
    cases = ET.parse(path).findall(".//testcase")
    passed = {case.get("name") for case in cases
              if not any(case.find(k) is not None for k in ("failure", "error", "skipped"))
              and case.get("status", "run") in ("run", "passed")}
    return [f"GPU test missing, failed or skipped: {name}" for name in sorted(required - passed)]


def build_issues(root, tracked, untracked):
    problems = []
    for name in sorted(untracked):
        if name.startswith(("Engine/", "Editor/", "samples/", "cmake/", "tools/", "Tools/")) and (
                name.endswith(("CMakeLists.txt", ".cpp", ".hpp", ".c", ".h", ".inl", ".cs", ".cmake", ".fsl"))):
            problems.append(f"Untracked build input: {name}")
    literal = re.compile(r'^\s*(add_subdirectory|include)\s*\(\s*"?([\w./+-]+)"?\s*(?:\)|\s)', re.M | re.I)
    indexed = {name.casefold() for name in tracked}
    for name in sorted(tracked):
        if not name.endswith("CMakeLists.txt") or "ThirdParty/" in name:
            continue
        source = root / name
        if not source.is_file():
            problems.append(f"Missing build file: {name}")
            continue
        for command, value in literal.findall(source.read_text(encoding="utf-8-sig")):
            if command.lower() == "include" and not value.endswith(".cmake"):
                continue
            target = source.parent / value
            if command.lower() == "add_subdirectory":
                target /= "CMakeLists.txt"
            rel = target.resolve().relative_to(root.resolve()).as_posix()
            if rel.casefold() not in indexed or not target.is_file():
                problems.append(f"{name} requires {rel}")
    return problems


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--gpu-report", type=Path)
    parser.add_argument("--gpu-regex", action="store_true")
    args = parser.parse_args()
    if args.gpu_regex:
        print("^(" + "|".join(sorted(GPU_CASES)) + ")$")
        return 0
    if args.gpu_report:
        issues = gpu_issues(args.gpu_report, GPU_CASES)
    else:
        root = Path(__file__).resolve().parents[2]

        def names(*options):
            data = subprocess.check_output(["git", "ls-files", "-z", *options], cwd=root)
            return set(data.decode("utf-8").split("\0")) - {""}

        issues = build_issues(root, names(), names("--others", "--exclude-standard"))
    for issue in issues:
        print(issue, file=sys.stderr)
    return int(bool(issues))


if __name__ == "__main__":
    sys.exit(main())
