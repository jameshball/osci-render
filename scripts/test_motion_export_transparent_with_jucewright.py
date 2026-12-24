#!/usr/bin/env python3
"""Export video with nothing behind the picture and check what is see-through.

Transparent takes over the codec (only ProRes 4444 keeps it), Black gives back
the codec chosen before, and the file's picture is see-through but for its lines.
"""
import json
import os
import platform
import shutil
import subprocess
import time
from pathlib import Path
from jucewright_osci_browser.cli import parse_args
from jucewright_osci_browser.session import BrowserSession

session = BrowserSession(parse_args())
if session.build_app_requested:
    session.build_app()
if not session.find_jucewright():
    session.build_jucewright()
destination = session.artifact_dir / "exported-transparent.mov"
destination.unlink(missing_ok=True)
keep = session.keep_app
session.keep_app = False
# A native save panel can't be driven: the app writes where automation says.
session.launch_app("motion-export-transparent", env={"OSCI_MOTION_EXPORT_FILE": str(destination)})
session.keep_app = keep


def command(*args):
    return subprocess.run(session.cli(*args), capture_output=True, text=True, check=True).stdout


def step(label, *args):
    if not session.run_step(label, session.cli(*args)):
        raise RuntimeError(label)


def nodes(value):
    if isinstance(value, dict):
        yield value
        for child in value.values():
            yield from nodes(child)
    elif isinstance(value, list):
        for child in value:
            yield from nodes(child)


def find(predicate):
    return next((node for node in nodes(json.loads(command("snapshot", "--json", "--full"))) if predicate(node)), None)


def ffmpeg():
    """The FFmpeg osci-motion downloads, else one on the PATH."""
    system = platform.system()
    if system == "Darwin":
        candidates = [Path.home() / "Library/Application Support/osci-render/ffmpeg"]
    elif system == "Windows":
        candidates = [Path(os.environ.get("APPDATA", "")) / "osci-render/ffmpeg.exe"]
    else:
        candidates = [Path.home() / ".config/osci-render/ffmpeg"]
    found = next((path for path in candidates if path.exists()), None)
    return str(found) if found is not None else shutil.which("ffmpeg")


def choose(option):
    """Click one half of Black | Transparent."""
    box = find(lambda node: node.get("name") == "Video background")["bounds"]
    command("click", "--name", "Video background", "--exact", "--position", f"{int(box['w'] * (0.75 if option == 'Transparent' else 0.25))},{int(box['h'] / 2)}")


def codec():
    return find(lambda node: node.get("name") == "Video codec")


try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("open example", "drop-files", "--file", session.root_dir / "Resources/motion/examples/Orbit.osci-motion", "--class", "MotionEditor", "--exact")
    command("wait-for-value", "--component-name", "Composition duration", "--value", "16.000s", "--timeout-ms", 60000)
    step("open file menu", "click", "--name", "File", "--exact", "--role", "menuItem")
    step("open export video", "click", "--name", "Export video...", "--exact")
    command("wait-for-locator", "--name", "Video background", "--exact")
    before = codec()["value"]
    step("black sheet screenshot", "screenshot", "--file", session.artifact_dir / "export-black.png")
    choose("Transparent")
    chosen = codec()
    if "4444" not in chosen["value"] or chosen.get("enabled", True):
        raise RuntimeError(f"Transparent should export as ProRes 4444 and nothing else, not {chosen}")
    choose("Black")
    if codec()["value"] != before or not codec().get("enabled", True):
        raise RuntimeError(f"Black should give back {before!r}, not {codec()}")
    choose("Transparent")
    time.sleep(0.5)
    step("transparent sheet screenshot", "screenshot", "--file", session.artifact_dir / "export-transparent.png")
    step("export video", "click", "--name", "Choose file and export...", "--exact")
    for _ in range(600):
        if find(lambda node: str(node.get("name", "")).startswith("Exported ")) is not None:
            break
        time.sleep(1)
    else:
        raise RuntimeError("The export never finished")
    binary = ffmpeg()
    if binary is None:
        print("Motion export-transparent smoke passed the UI; no FFmpeg to inspect the file")
    else:
        probe = subprocess.run([binary, "-hide_banner", "-i", str(destination)], capture_output=True, text=True).stderr
        stream = next((line for line in probe.splitlines() if "Video:" in line), "")
        if "prores" not in stream or "yuva" not in stream:
            raise RuntimeError(f"Expected ProRes with alpha, got: {stream.strip()}")
        size = 128
        alpha = subprocess.run([binary, "-v", "error", "-ss", "2", "-i", str(destination), "-frames:v", "1", "-vf", f"alphaextract,scale={size}:{size}:flags=area", "-pix_fmt", "gray", "-f", "rawvideo", "-"], capture_output=True, check=True).stdout
        clear = sum(value < 8 for value in alpha) / len(alpha)
        if clear < 0.3 or max(alpha) < 60:
            raise RuntimeError(f"Expected clear all round solid lines: {clear:.0%} clear, most solid {max(alpha)}")
        print(f"Motion export-transparent smoke passed: {clear:.0%} of the picture clear, most solid {max(alpha)} of 255")
finally:
    if not keep:
        session.stop_app()
