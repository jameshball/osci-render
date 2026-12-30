#!/usr/bin/env python3
"""Compile and run Motion's independent C++20 model, render and editor math tests."""
import argparse
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--cxx", default=os.environ.get("CXX"), help="C++20 compiler command; defaults to clang++, g++ or cl (MSVC)")
parser.add_argument("--sanitizer", choices=("address", "thread"), help="Address includes undefined-behaviour checks")
parser.add_argument("--filter", default="", help="Case-insensitive test filename substring")
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
# Windows' own headers define these as macros, so code that uses one as a name
# builds everywhere else and not there.
taken = re.compile(r"\b(?:near|far|small|hyper|interface)\b")
# osci-motion runs on macOS 10.13, and std::filesystem needs 10.15. Newer Xcodes
# build it without a word.
newer = re.compile(r"std::filesystem|<filesystem>")
aside = re.compile(r'"(?:\\.|[^"\\])*"|//.*$')
clashes = []
for source in sorted(path for folder in ("Source/motion", "tests") for path in (root / folder).rglob("*") if path.suffix in (".h", ".cpp") and "third_party" not in path.parts and not path.stem.endswith(("_linux", "_mac"))):
    for number, line in enumerate(source.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        found = taken.search(aside.sub("", line))
        if found:
            clashes.append(f"{source.relative_to(root)}:{number}: '{found.group()}' is a macro on Windows: use another name")
for source in sorted(path for path in (root / "Source").rglob("*") if path.suffix in (".h", ".cpp", ".mm")):
    for number, line in enumerate(source.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        if newer.search(line.split("//")[0]):
            clashes.append(f"{source.relative_to(root)}:{number}: std::filesystem needs macOS 10.15, and osci-motion runs on 10.13: use juce::File")
if clashes:
    raise SystemExit("\n".join(clashes))
compiler = shlex.split(args.cxx) if args.cxx else [shutil.which("clang++") or shutil.which("g++") or shutil.which("cl") or ""]
if not compiler or not compiler[0]:
    parser.error("A C++20 compiler is required; set CXX or pass --cxx.")
# MSVC (cl, from a Visual Studio developer prompt) takes its own flags.
msvc = Path(compiler[0]).stem.lower() == "cl"
tests = sorted(path for path in (root / "tests/motion").glob("*Tests.cpp") if args.filter.lower() in path.name.lower())
if not tests:
    parser.error("No tests matched --filter.")
flags = ["/nologo", "/std:c++20", "/EHsc", "/W3", "/O1", "/Zi"] if msvc else ["-std=c++20", "-Wall", "-Wextra", "-pthread", "-O1", "-g"]
if args.sanitizer:
    if msvc:
        parser.error("Sanitizers are only wired up for clang++ and g++.")
    flags += ["-fno-omit-frame-pointer", "-fsanitize=" + ("address,undefined" if args.sanitizer == "address" else "thread")]
with tempfile.TemporaryDirectory(prefix="motion-portable-tests-") as directory:
    for source in tests:
        executable = Path(directory) / (source.stem + (".exe" if os.name == "nt" else ""))
        print(f"Building and running {source.stem}", flush=True)
        output = [f"/Fe:{executable}", f"/Fo:{Path(directory) / source.stem}.obj", f"/Fd:{Path(directory) / source.stem}.pdb"] if msvc else ["-o", str(executable)]
        subprocess.run(compiler + flags + [str(source)] + output, cwd=root, check=True, timeout=180)
        subprocess.run([str(executable)], cwd=root, check=True, timeout=180)
print(f"All {len(tests)} Motion portable test executables passed.", flush=True)
