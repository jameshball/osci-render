#!/usr/bin/env python3
"""Export video with the beam as its audio and check the file it writes.

A project without sound offers no audio by default. Chosen as Beam XY, the
video carries the beam's two channels, and the Exported notice waits to be
dismissed rather than going by itself.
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
destination = session.artifact_dir / "exported-beam.mp4"
destination.unlink(missing_ok=True)
keep = session.keep_app
session.keep_app = False
# A native save panel can't be driven: the app writes where automation says.
session.launch_app("motion-export-video-audio", env={"OSCI_MOTION_EXPORT_FILE": str(destination)})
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


def channel_volume(binary, channel):
    output = subprocess.run([binary, "-hide_banner", "-i", str(destination), "-af", f"pan=mono|c0=c{channel},volumedetect", "-f", "null", "-"], capture_output=True, text=True).stderr
    line = next(line for line in output.splitlines() if "mean_volume" in line)
    return float(line.split("mean_volume:")[1].split("dB")[0])


try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    # Orbit has no audio track.
    step("open example", "drop-files", "--file", session.root_dir / "Resources/motion/examples/Orbit.osci-motion", "--class", "MotionEditor", "--exact")
    command("wait-for-value", "--component-name", "Composition duration", "--value", "16.000s", "--timeout-ms", 60000)
    step("open file menu", "click", "--name", "File", "--exact", "--role", "menuItem")
    step("open export video", "click", "--name", "Export video...", "--exact")
    command("wait-for-locator", "--name", "Video audio", "--exact")
    audio = find(lambda node: node.get("name") == "Video audio")
    if audio.get("value") != "None":
        raise RuntimeError(f"A project without sound should export no audio by default, not {audio.get('value')!r}")
    step("export video sheet screenshot", "screenshot", "--file", session.artifact_dir / "export-video-sheet.png")
    step("choose beam xy", "select-option", "--name", "Video audio", "--exact", "--text", "Scope XY")
    step("export video", "click", "--name", "Choose file and export...", "--exact")
    for _ in range(600):
        if destination.exists() and destination.stat().st_size > 0:
            break
        time.sleep(1)
    else:
        raise RuntimeError("The export never wrote its file")
    exported = find(lambda node: str(node.get("name", "")).startswith("Exported "))
    for _ in range(60):
        if exported is not None:
            break
        time.sleep(1)
        exported = find(lambda node: str(node.get("name", "")).startswith("Exported "))
    if exported is None:
        raise RuntimeError("No Exported notice after the export")
    # The notice waits for the user: still there well after a timed one goes.
    time.sleep(20)
    if find(lambda node: str(node.get("name", "")).startswith("Exported ")) is None:
        raise RuntimeError("The Exported notice went by itself")
    step("exported screenshot", "screenshot", "--file", session.artifact_dir / "exported.png")
    binary = ffmpeg()
    if binary is None:
        print("Motion export-video-audio smoke passed the UI; no FFmpeg to inspect the file")
    else:
        probe = subprocess.run([binary, "-hide_banner", "-i", str(destination)], capture_output=True, text=True).stderr
        stream = next((line for line in probe.splitlines() if "Audio:" in line), "")
        if "stereo" not in stream:
            raise RuntimeError(f"Expected the beam's X and Y as stereo, got: {stream.strip()}")
        x, y = channel_volume(binary, 0), channel_volume(binary, 1)
        if x < -60 or y < -60:
            raise RuntimeError(f"The beam's audio is silent: X {x} dB, Y {y} dB")
        print(f"Motion export-video-audio smoke passed: {stream.split('Audio:')[1].strip()}, X {x} dB, Y {y} dB")
finally:
    if not keep:
        session.stop_app()
