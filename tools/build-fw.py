# SPDX-License-Identifier: GPL-3.0-only
"""Build the FM-1 firmware on Windows with JieLi's Windows toolchain, no Docker or WSL.

Melodee's tools/build.py runs the JieLi *Linux* toolchain natively or in Docker. The Windows
toolchain 2.5.3 carries the same compiler (clang 4.0.1, pi32v2), so this wrapper imports
build.py unchanged and only maps its four tools to the Windows binaries:

    pi32v2/bin/clang    -> pi32/bin/clang.exe
    pi32v2/bin/ld       -> pi32/bin/pi32v2-ld.exe
    common/bin/objcopy  -> pi32/bin/llvm-objcopy.exe
    common/bin/objdump  -> pi32/bin/llvm-objdump.exe

    python tools/build-fw.py [--platform] [--drelva] [build.py arguments]

--drelva (implies --platform) builds the Drelva Vave image: DRELVA_APP=1, one CPU core.

JIELI_WIN (default %LOCALAPPDATA%/drelva-cc/jieli) is the toolchain, extracted from JieLi's
2.5.3.exe with innoextract (the installer itself insists on JieLi's CodeBlocks). AC79_SDK
(default %LOCALAPPDATA%/drelva-cc/fw-AC79_AIoT_SDK) holds the three SDK files the package uses.
"""
import hashlib
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
# --platform builds the Drelva fork in platform/; without it, the untouched Melodee in base/
ECO = "--eco" in sys.argv          # the second OS, Ecossistema (implies --drelva)
DRELVA = "--drelva" in sys.argv or ECO
TREE = ROOT / ("platform" if "--platform" in sys.argv or DRELVA else "base")
BASE_TOOLS = TREE / "tools"
LOCAL = Path(os.environ.get("LOCALAPPDATA", "")) / "drelva-cc"
JIELI = Path(os.environ.get("JIELI_WIN", LOCAL / "jieli")) / "pi32" / "bin"
CLANG_SHA256 = "d4bc97cf421c1ccc373dd8924ce88720ff7457b3f1478d15df4aeda6ae923bce"   # FM1 Open's pin for 2.5.3
TOOLS = {
    "pi32v2/bin/clang": "clang.exe",
    "pi32v2/bin/ld": "pi32v2-ld.exe",
    "common/bin/objcopy": "llvm-objcopy.exe",
    "common/bin/objdump": "llvm-objdump.exe",
    "pi32v2/bin/llvm-link": "llvm-link.exe",          # the Drelva image only (platform/tools/build.py)
}


def main():
    clang = JIELI / "clang.exe"
    if not clang.exists():
        raise SystemExit(f"build-fw: no toolchain at {JIELI}")
    if hashlib.sha256(clang.read_bytes()).hexdigest() != CLANG_SHA256:
        raise SystemExit("build-fw: clang.exe is not the one of JieLi toolchain 2.5.3")
    os.environ.setdefault("AC79_SDK", str(LOCAL / "fw-AC79_AIoT_SDK"))
    os.environ.setdefault("PYTHONUTF8", "1")
    sys.path.insert(0, str(BASE_TOOLS))
    sys.argv[0] = str(BASE_TOOLS / "build.py")
    for flag in ("--platform", "--drelva", "--eco"):
        if flag in sys.argv:
            sys.argv.remove(flag)
    if DRELVA:
        os.environ["DRELVA_APP"] = "1"
        if ECO:
            os.environ["DV_OS"] = "eco"
        os.environ.setdefault("MELODEE_DUAL_CORE", "0")
    import build  # Melodee's build, unmodified

    def tc(tool, *args):
        rel = [str(Path(a).resolve().relative_to(build.SRC)) if isinstance(a, Path) else a for a in args]
        if tool == "cc":
            tool, rel = "pi32v2/bin/clang", ["-target", "pi32v2", *rel]
        if tool not in TOOLS:
            raise SystemExit(f"build-fw: no Windows mapping for {tool}")
        r = subprocess.run([str(JIELI / TOOLS[tool]), *rel], cwd=build.SRC, capture_output=True, text=True,
                           encoding="utf-8", errors="replace")
        if r.returncode:
            sys.stderr.write(r.stdout + r.stderr)
            raise SystemExit(f"build: {tool} failed")
        if r.stderr.strip():
            sys.stderr.write(r.stderr)
        return r.stdout

    build.tc = tc
    build.toolchain = lambda: JIELI
    build.use_docker = lambda: False
    build.main()


if __name__ == "__main__":
    main()
