"""Build the v1.0.0 Windows archives and offline, hash-checking assembler."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

VERSION = "v1.0.0"
PREFIX = f"RSV-{VERSION}-win-x64-"
GROUPS = ("App", "Models", "Runtime-1", "Runtime-2", "Runtime-3")
# Split this pinned PyTorch runtime on DLL boundaries, not into raw archive volumes.
GPU_PART = {"torch_cuda.dll", "cudnn_engines_precompiled64_9.dll",
            "cusparse64_12.dll", "cufft64_11.dll", "curand64_10.dll"}


def digest(path):
    value = sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(2**20), b""):
            value.update(chunk)
    return value.hexdigest()


def group(path):
    if path.parts[0] == "models":
        return "Models"
    if path.parts[0] != "runtime":
        return "App"
    if (path.parent.as_posix() == "runtime/python/Lib/site-packages/torch/lib"
            and path.suffix == ".dll" and path.name != "torch_cpu.dll"):
        return "Runtime-2" if path.name in GPU_PART else "Runtime-3"
    return "Runtime-1"


def archives(package, assets):
    groups = {name: [] for name in GROUPS}
    for file in package.rglob("*"):
        if not file.is_file():
            continue
        relative = file.relative_to(package)
        if (file.is_symlink() or "__pycache__" in relative.parts
                or file.suffix.lower() in {".pdb", ".pyc", ".whl", ".docx", ".pfx", ".key"}
                or file.name in {"direct_url.json", "c_rehash.pl", "HANDOFF.txt",
                                 "gee_fetch.py", "branch_checks.exe", ".env"}):
            raise ValueError(f"Check release content: {relative}")
        groups[group(relative)].append(relative)

    def pack(name):
        if not groups[name]:
            raise ValueError(f"Missing {name} files")
        path = assets / f"{PREFIX}{name}.zip"
        with ZipFile(path, "x", compression=ZIP_DEFLATED, compresslevel=5) as archive:
            for relative in sorted(groups[name]):
                archive.write(package / relative, relative.as_posix())
        if path.stat().st_size >= 2**31:
            raise ValueError(f"Release attachment too large: {path}")
        with ZipFile(path) as archive:
            if archive.testzip() is not None:
                raise ValueError(f"Invalid ZIP: {path}")

    with ThreadPoolExecutor(4) as pool:
        list(pool.map(pack, GROUPS))


def assembler(assets):
    files = [assets / f"{PREFIX}{name}.zip" for name in GROUPS]
    pairs = ";".join(f"'{f.name}'='{digest(f)}'" for f in files)
    # Keep cmd ASCII. Read the directory as data so spaces and non-ASCII paths work.
    ps = [
        "$ErrorActionPreference='Stop'",
        "$root=$env:RSV_ROOT",
        f"$dest=Join-Path $root 'RSV-{VERSION}'",
        "if(Test-Path -LiteralPath $dest){ throw 'RSV folder exists. Use an empty folder.' }",
        "$files=[ordered]@{" + pairs + "}",
        "foreach($n in $files.Keys){ Write-Host Checking $n; "
        "$path=Join-Path $root $n; "
        "$hash=[Security.Cryptography.SHA256]::Create(); $stream=[IO.File]::OpenRead($path); "
        "try { $actual=[BitConverter]::ToString($hash.ComputeHash($stream)).Replace('-','') } "
        "finally { $stream.Dispose(); $hash.Dispose() }; "
        "if($actual -ne $files[$n])"
        "{ throw ('SHA-256 mismatch: '+$n) } }",
        "[void][Reflection.Assembly]::Load('System.IO.Compression.FileSystem, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089')",
        "$work=Join-Path $root ('rsv-'+[guid]::NewGuid().ToString('N').Substring(0,8))",
        "foreach($n in $files.Keys){ Write-Host Extracting $n; "
        "[IO.Compression.ZipFile]::ExtractToDirectory((Join-Path $root $n),$work) }",
        "[IO.Directory]::Move($work,$dest)",
        "Write-Host 'Ready. Open Start-Seed47.cmd in' $dest",
    ]
    command = "\r\n".join([
        "@echo off", "setlocal DisableDelayedExpansion", 'set "RSV_ROOT=%~dp0"',
        'set "PSModulePath="',
        'powershell.exe -NoLogo -NoProfile -NonInteractive -Command "' + ";".join(ps) + '"',
        'set "RSV_EXIT=%errorlevel%"', 'if not "%RSV_EXIT%"=="0" echo Assembly failed.',
        'if /i not "%~1"=="/quiet" pause', 'exit /b %RSV_EXIT%', "",
    ])
    script = assets / f"Assemble-{VERSION}.cmd"
    with script.open("xb") as stream:
        stream.write(command.encode("ascii"))
    files.extend([script, assets / "User-Manual-zh-CN.pdf", assets / "Example-Data.zip"])
    with (assets / "SHA256SUMS.txt").open("x", encoding="ascii", newline="\n") as stream:
        for file in sorted(files):
            stream.write(f"{digest(file)}  {file.name}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("assets", type=Path)
    args = parser.parse_args()
    if args.assets.resolve().is_relative_to(args.package.resolve()):
        parser.error("Place assets outside the staged package")
    for path in ["remote_sampling_validator.exe", "Start-Seed47.cmd", "docs/User-Manual-zh-CN.pdf",
                 "licenses/THIRD-PARTY-NOTICES.txt", "models/Seed47_Model_Handoff/manifest.json",
                 "runtime/python/python.exe", "python/seed47/worker.py"]:
        if not (args.package / path).is_file():
            parser.error(f"Missing release file: {path}")
    for path in ["User-Manual-zh-CN.pdf", "Example-Data.zip"]:
        if not (args.assets / path).is_file():
            parser.error(f"Missing attachment: {path}")
    archives(args.package, args.assets)
    assembler(args.assets)
