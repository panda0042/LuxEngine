import hashlib
from pathlib import Path
import tempfile
import urllib.request


REVISION = "a291cc7d2cc642a51566f3dfd5376f635cd1b284"
FILES = {
    "LICENSE.txt": (27176, "8e8c157bbe2f7cfbbd25aa02b42c9f867fe71728"),
    "include/nvsdk_ngx.h": (40108, "97c87dc41a59a91d79702a95cbfb2691d3a7da2f"),
    "include/nvsdk_ngx_defs.h": (44313, "807fa2475e90214f6846b9b4840be92e7bd66b5b"),
    "include/nvsdk_ngx_helpers.h": (39321, "039c0799e94d037d57b84cb772db7f857b625bfc"),
    "include/nvsdk_ngx_params.h": (7744, "014d9f4adec600ea3677947b7f98258da9f9c7fc"),
    "lib/Windows_x86_64/rel/nvngx_dlss.dll": (58977904, "dc5f2058fe755d10765514b7a4a33b45e0702992"),
    "lib/Windows_x86_64/x64/nvsdk_ngx_d.lib": (5222618, "6887933ffaadf9453a1b0dba25144438ee5e4567"),
    "lib/Windows_x86_64/x64/nvsdk_ngx_d_dbg.lib": (5456736, "08935094225cf27080dceb8b489b25390d404cfe"),
}


def git_blob_hash(path):
    digest = hashlib.sha1(f"blob {path.stat().st_size}\0".encode("ascii"))
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def install_sdk(root):
    for name, (size, checksum) in FILES.items():
        path = root / name
        if path.is_file() and path.stat().st_size == size and git_blob_hash(path) == checksum:
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        url = f"https://raw.githubusercontent.com/NVIDIA/DLSS/{REVISION}/{name}"
        with tempfile.TemporaryDirectory(dir=path.parent) as staging:
            candidate = Path(staging) / path.name
            count = 0
            with urllib.request.urlopen(url, timeout=45) as response, candidate.open("wb") as output:
                for chunk in iter(lambda: response.read(1024 * 1024), b""):
                    count += len(chunk)
                    if count > size:
                        raise ValueError(f"NVIDIA SDK file exceeds expected size: {name}")
                    output.write(chunk)
            if count != size or git_blob_hash(candidate) != checksum:
                raise ValueError(f"NVIDIA SDK file failed verification: {name}")
            candidate.replace(path)


if __name__ == "__main__":
    target = Path(__file__).resolve().parents[1] / "external" / "LuxNvidiaDLSS"
    install_sdk(target)
    print(f"NVIDIA DLSS SDK: {target}")
