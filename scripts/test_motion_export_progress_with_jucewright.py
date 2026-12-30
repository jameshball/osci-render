#!/usr/bin/env python3
"""A long export counts the frames it works out before it draws any, for a video and for the beam's sound, and Cancel stops it soon."""
import re
import time
from jucewright_osci_browser.driver import Driver

app = Driver()
session, command, step, save = app.session, app.command, app.step, app.save
LONG = 8000
lit = {"name": "Long export", "duration": LONG, "bpm": 120, "sampleRate": 192000, "objects": [
    {"name": "Floor", "generator": "grid", "track": "Floor", "properties": {"rotation.x": -70, "position.y": -.5}},
    {"name": "Ring", "generator": "torus", "track": "Ring", "keys": {"rotation.y": [[0, 0, "linear"], [LONG, 90 * LONG, "linear"]]}},
    {"name": "Light", "generator": "pointLight", "track": "Light", "properties": {"light.intensity": 2, "light.shadows": 100, "position.y": 1}}]}


def words():
    """Everything the window says, as one text."""
    return "\n".join(str(node.get(key)) for node in app.find_all() for key in ("name", "text", "value") if node.get(key))


def counted(pattern, seconds=60):
    """The number `pattern` finds in what is shown, once there is one above 0."""
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        found = re.search(pattern, words())
        if found and float(found.group(1)) > 0:
            return float(found.group(1))
        time.sleep(.2)
    raise RuntimeError(f"Nothing like {pattern} is shown")


def moves(pattern, picture):
    first = counted(pattern)
    save(picture)
    app.expect(f"{pattern} stays at {first}", lambda: counted(pattern) > first, 30)


def cancelled(gone, what):
    start = time.monotonic()
    app.expect(f"{what} is still there 10 s after Cancel", gone, 10)
    print(f"{what}: gone {time.monotonic() - start:.1f} s after Cancel")


def export(menu, destination):
    app.launch("motion-export-progress", env={"OSCI_MOTION_EXPORT_FILE": str(destination)})
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Long export", "--timeout-ms", 60000)
    step("open file menu", "click", "--name", "File", "--exact", "--role", "menuItem")
    step(menu, "click", "--name", menu, "--exact")
    if menu == "Export audio...":
        step("choose the beam", "select-option", "--name", "Audio export form", "--exact", "--text", "Scope XYZ")
    step("start", "click", "--name", "Choose file and export...", "--exact")


project = app.make(lit, "long")
with app:
    video, audio = session.artifact_dir / "long.mp4", session.artifact_dir / "long.wav"
    export("Export video...", video)
    moves(r"Working out frames, (\d+) of 480000", "video")
    step("cancel", "click", "--name", "Cancel video preparation", "--exact")
    cancelled(lambda: "Working out frames" not in words() and "Cancelling" not in words(), "The video's sheet")
    save("video-cancelled")
    export("Export audio...", audio)
    moves(r"long\.wav.*?([\d.]+)%", "audio")
    step("cancel", "click", "--component-name", "Status action")
    cancelled(lambda: "Cancelling" not in words() and "Exporting" not in words(), "The sound's line")
    save("audio-cancelled")
    if video.exists() or audio.exists():
        raise RuntimeError("A cancelled export left a file")
    print("Long exports count their frames and stop when cancelled.")
