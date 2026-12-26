#!/usr/bin/env python3
"""The composition's end is dragged by its handle: out, back to its last clip where it stops, and undone."""
import time
from jucewright_osci_browser.driver import Driver

app = Driver.start("motion-composition-end")
session, command, step, find = app.session, app.command, app.step, app.find_all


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


project = app.make({"name": "End", "duration": 12, "bpm": 120, "sampleRate": 192000, "objects": [
    {"name": "Flower", "generator": "rose", "track": "Shapes", "start": 0, "duration": 6}]}, "end")
with app:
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
