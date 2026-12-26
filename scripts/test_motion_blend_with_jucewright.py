#!/usr/bin/env python3
"""Clips dragged over each other blend: chosen on the timeline, changed in Properties, removed with Delete, made again where they meet."""
import time
from jucewright_osci_browser.driver import Driver

app = Driver.start("motion-blend")
session, command, step, find = app.session, app.command, app.step, app.find_all


def title():
    found = find(componentName="Inspector title")
    return found[0].get("text") or found[0].get("title") if found else ""


def expect(wanted, label):
    for _ in range(30):
        if title() == wanted:
            return
        time.sleep(.2)
    raise RuntimeError(f"{label}: Properties shows {title()!r}, not {wanted!r}")


project = app.make({"name": "Blend", "duration": 16, "bpm": 120, "sampleRate": 192000, "objects": [
    {"name": "Flower", "generator": "rose", "track": "Shapes", "start": 0, "duration": 6},
    {"name": "Star", "generator": "star", "track": "Shapes", "start": 6, "duration": 6}]}, "blend")
with app:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Blend", "--timeout-ms", 60000)
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    timeline = find(**{"class": "MotionTimelineView"})[0]["bounds"]
    # Low in the first row, off the beam share along its top; 70 px a second from the names' edge.
    left, row, second = timeline["x"] + 184, timeline["y"] + 70, 70
    step("drag the star over the flower", "drag-xy", left + 9 * second, row, left + 7.5 * second, row, "--steps", 14)
    # It blends from 4.5 s to 6 s: above its curve is the flower, under it the star.
    middle = timeline["y"] + 66
    step("choose the clip above the curve", "click-xy", left + 4.8 * second, middle - 7)
    expect("Flower", "above a blend's curve")
    step("choose the clip under it", "click-xy", left + 5.7 * second, middle + 7)
    expect("Star", "under a blend's curve")
    step("choose the blend", "click-xy", left + 5.25 * second, middle)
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
    # A clip that ends with its blend can still be chosen, trimmed and moved out.
    step("shorten the star to its blend", "drag-xy", left + 11.5 * second - 3, row, left + 5.75 * second, row, "--steps", 14)
    step("choose what blends all along", "click-xy", left + 5.6 * second, middle + 8)
    expect("Star", "a clip that only blends")
    print("Motion blend smoke passed")
