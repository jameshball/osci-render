#!/usr/bin/env python3
"""Clips dragged over each other blend: chosen on the timeline, changed in Properties, removed with Delete, made again where they meet."""
import json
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
keep = session.keep_app
session.keep_app = False
session.launch_app("motion-blend")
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


def title():
    found = find(componentName="Inspector title")
    return found[0].get("text") or found[0].get("title") if found else ""


def expect(wanted, label):
    for _ in range(30):
        if title() == wanted:
            return
        time.sleep(.2)
    raise RuntimeError(f"{label}: Properties shows {title()!r}, not {wanted!r}")


recipe = session.artifact_dir / "blend.recipe.json"
project = session.artifact_dir / "blend.osci-motion"
recipe.write_text(json.dumps({"name": "Blend", "duration": 16, "bpm": 120, "sampleRate": 192000, "objects": [
    {"name": "Flower", "generator": "rose", "track": "Shapes", "start": 0, "duration": 6},
    {"name": "Star", "generator": "star", "track": "Shapes", "start": 6, "duration": 6}]}))
app = Path(session.app_path)
executable = app / "Contents/MacOS" / app.stem if app.suffix == ".app" else app
subprocess.run([str(executable), "make", str(recipe), f"--out={project}"], check=True, capture_output=True)
try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Blend", "--timeout-ms", 60000)
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    timeline = find(**{"class": "MotionTimelineView"})[0]["bounds"]
    # Low in the first row, off the beam share along its top; 70 px a second from the names' edge.
    left, row, second = timeline["x"] + 184, timeline["y"] + 70, 70
    step("drag the star over the flower", "drag-xy", left + 9 * second, row, left + 7.5 * second, row, "--steps", 14)
    step("choose the blend", "click-xy", left + 5.2 * second, row)
    expect("Flower into Star", "a blend chosen on the timeline")
    step("draw instead", "click", "--name", "Blend: Draw")
    if find(componentName="Pieces", visible=True):
        raise RuntimeError("Only a morph has pieces")
    step("morph again", "click", "--name", "Blend: Morph")
    step("delete it", "press", "delete", "--class", "MotionTimelineView")
    expect("Composition", "a removed blend")
    # Resting where the two meet offers to blend them.
    join = round(left + 5.25 * second)
    step("rest on the join", "hover", join, row)
    time.sleep(.6)
    step("press its button", "click-xy", join, timeline["y"] + 58)
    expect("Flower into Star", "a join blended")
    session.wait_for_undo("Blend clips")
    print("Motion blend smoke passed")
finally:
    session.stop_app()
