#!/usr/bin/env python3
"""The composition's end is dragged by its handle: out, back to its last clip where it stops, and undone."""
import json
import subprocess
import sys
import time
from pathlib import Path
from jucewright_osci_browser.cli import parse_args
from jucewright_osci_browser.session import BrowserSession

session = BrowserSession(parse_args())
if session.build_app_requested:
    session.build_app()
if not session.find_jucewright():
    session.build_jucewright()
keep = session.keep_app
session.keep_app = False
session.launch_app("motion-composition-end")
session.keep_app = keep


def command(*args):
    return subprocess.run(session.cli(*[str(arg) for arg in args]), capture_output=True, text=True, check=True).stdout


def step(label, *args):
    if not session.run_step(label, session.cli(*[str(arg) for arg in args])):
        raise RuntimeError(label)


def nodes(value):
    if isinstance(value, dict):
        yield value
        for child in value.values():
            yield from nodes(child)
    elif isinstance(value, list):
        for child in value:
            yield from nodes(child)


def find(**wanted):
    return [node for node in nodes(json.loads(command("snapshot", "--json", "--full"))) if all(node.get(key) == value for key, value in wanted.items())]


def duration():
    command("click-xy", timeline["x"] + 400, timeline["y"] + 180)
    found = find(componentName="Composition duration")
    return found[0].get("text") or found[0].get("value") if found else ""


def expect(wanted, label):
    shown = ""
    for _ in range(20):
        shown = duration()
        if shown.startswith(wanted):
            return
        time.sleep(.2)
    raise RuntimeError(f"{label}: the duration is {shown!r}, not {wanted!r}")


recipe = session.artifact_dir / "end.recipe.json"
project = session.artifact_dir / "end.osci-motion"
recipe.write_text(json.dumps({"name": "End", "duration": 12, "bpm": 120, "sampleRate": 192000, "objects": [
    {"name": "Flower", "generator": "rose", "track": "Shapes", "start": 0, "duration": 6}]}))
app = Path(session.app_path)
executable = app / "Contents/MacOS" / app.stem if app.suffix == ".app" else app
subprocess.run([str(executable), "make", str(recipe), f"--out={project}"], check=True, capture_output=True)
try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "End", "--timeout-ms", 60000)
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    timeline = find(**{"class": "MotionTimelineView"})[0]["bounds"]
    left, band, second = timeline["x"] + 184, timeline["y"] + 38, 70
    handle = 4
    command("screenshot", "--file", session.artifact_dir / "end-rest.png")
    step("rest on the end", "hover", left + 12 * second + handle, band)
    command("screenshot", "--file", session.artifact_dir / "end-hover.png")
    step("drag the end out", "drag-xy", left + 12 * second + handle, band, left + 14 * second + handle, band, "--steps", 12)
    expect("14", "dragged out")
    step("drag it past the clip", "drag-xy", left + 14 * second + handle, band, left + 3 * second + handle, band, "--steps", 20)
    command("screenshot", "--file", session.artifact_dir / "end-short.png")
    expect("6", "stopped at the clip")
    # Now the clip fills it, so they shorten together.
    step("drag it again", "drag-xy", left + 6 * second + handle, band, left + 3 * second + handle, band, "--steps", 12)
    expect("3", "taking the clip along")
    session.wait_for_undo("Change composition duration")
    step("undo it", "press", "cmd+z", "--class", "MotionTimelineView")
    expect("6", "undone")
    print("Motion composition end smoke passed")
finally:
    session.stop_app()
