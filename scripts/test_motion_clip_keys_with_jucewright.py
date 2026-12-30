#!/usr/bin/env python3
"""A clip's key diamonds are dragged on the clip itself, all the keys at that time together,
while the rest of the clip moves and trims it; and still clips last as long as the composition is made."""
import struct
import time
import xml.etree.ElementTree as ET
from jucewright_osci_browser.driver import Driver, nodes

app = Driver.start("motion-clip-keys")
session, command, step, save = app.session, app.command, app.step, app.save

moving = {"position.x": [[1, -.5, "linear"], [2, 0, "linear"], [4, .5, "linear"]], "position.y": [[1, 0, "linear"], [2, .5, "linear"]]}
project = app.make({"name": "Clip keys", "duration": 12, "bpm": 120, "sampleRate": 192000, "objects": [
    {"name": "Mover", "generator": "rose", "track": "Moves", "start": 1, "duration": 6, "keys": moving,
     "effects": [{"type": "bulge", "keys": {"bulge": [[2, .1], [5, .5]]}}]},
    {"name": "Opens", "generator": "star", "track": "Edge", "start": 1, "duration": 6, "keys": {"rotation.z": [[0, 0, "linear"], [3, 90, "linear"]]}},
    {"name": "Fills", "generator": "ellipse", "track": "Still"},
    {"name": "Spins", "generator": "polygon", "track": "Keyed", "keys": {"rotation.z": [[0, 0, "linear"], [6, 90, "linear"]]}},
    {"name": "Held", "generator": "ring", "track": "Locked", "start": 1, "duration": 6, "keys": {"rotation.z": [[2, 0, "linear"], [4, 90, "linear"]]}},
    {"name": "Tiny", "generator": "arc", "track": "Short", "start": 2, "duration": .4, "keys": {"rotation.z": [[.2, 0, "linear"]]}}]}, "keys")
data = project.read_bytes()
tree = ET.fromstring(data[8:8 + struct.unpack("<I", data[4:8])[0]])
next(track for track in tree.iter("track") if track.get("name") == "Locked").set("locked", "1")
text = ET.tostring(tree, encoding="utf-8")
project.write_bytes(data[:4] + struct.pack("<I", len(text)) + text + b"\0")


def clip(name):
    """A clip as the project saves it: its start, its end, and each property's key times, its effects' too."""
    step("save", "press", "command + s", "--class", "MotionEditor")
    time.sleep(.5)
    data = project.read_bytes()
    tree = ET.fromstring(data[8:8 + struct.unpack("<I", data[4:8])[0]])
    found = next(item for item in tree.iter("clip") if item.get("name") == name)
    keys = {prop.get("name"): [round(float(key.get("time")), 3) for key in prop.findall("key")] for prop in found.iter("property") if prop.find("key") is not None}
    start = float(found.get("start"))
    return round(start, 3), round(start + float(found.get("duration")), 3), keys


def same(shown, wanted, what):
    if shown != wanted:
        raise RuntimeError(f"{what}: {shown}, not {wanted}")


def undo():
    step("undo", "press", "cmd+z", "--class", "MotionTimelineView")


with app:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Clip keys", "--timeout-ms", 60000)
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    view = app.find(**{"class": "MotionTimelineView"})["bounds"]
    x_of = lambda seconds: view["x"] + 184 + round(seconds * 70)
    # Of the first two rows: the diamonds along a clip's foot, and the clip above them.
    # Clear of the line that shares the beam, too.
    foot, edge_foot, body = view["y"] + 72, view["y"] + 104, view["y"] + 57
    start = clip("Mover")
    first = {"position.x": [1, 2, 4], "position.y": [1, 2], "bulge": [2, 5]}
    same(start, (1, 7, first), "as made")

    save("rest")
    step("rest on a diamond", "mouse-move", x_of(3), foot)
    time.sleep(.3)
    save("hover")
    step("press it", "mouse-down", x_of(3), foot)
    step("drag it", "mouse-move", x_of(3.2), foot)
    step("drag it on", "mouse-move", x_of(3.5), foot)
    save("dragging")
    step("let go", "mouse-up", x_of(3.5), foot)
    session.wait_for_undo("Move keys")
    save("dragged")
    same(clip("Mover"), (1, 7, {"position.x": [1, 2.5, 4], "position.y": [1, 2.5], "bulge": [2.5, 5]}), "three keys together, and nothing else")
    undo()
    same(clip("Mover"), start, "one step back")

    step("press it again", "mouse-down", x_of(3), foot)
    step("drag it out of the clip", "mouse-move", x_of(8.5), foot)
    save("kept-inside")
    step("think better of it", "press", "escape", "--class", "MotionTimelineView")
    step("release", "mouse-up", x_of(8.5), foot)
    same(clip("Mover"), start, "Escape puts it back")
    step("drag the last key past the end", "drag-xy", x_of(6), foot, x_of(9), foot, "--steps", 12)
    same(clip("Mover")[2]["bulge"], [2, 6], "it stops at the clip's end")
    undo()

    step("drag the clip by its foot, beside a diamond", "drag-xy", x_of(4), foot, x_of(5), foot, "--steps", 10)
    session.wait_for_undo("Move Mover")
    same(clip("Mover"), (2, 8, first), "the clip moves")
    undo()
    step("drag the clip above a diamond", "drag-xy", x_of(3), body, x_of(4), body, "--steps", 10)
    same(clip("Mover"), (2, 8, first), "the clip moves above a diamond too")
    undo()

    # A key at a clip's start: its very edge trims, the diamond beside it moves the key.
    opens = clip("Opens")
    step("trim by the edge", "drag-xy", x_of(1) + 2, edge_foot, x_of(2) + 2, edge_foot, "--steps", 10)
    same(clip("Opens")[:2], (2, 7), "trimmed")
    undo()
    same(clip("Opens"), opens, "untrimmed")
    step("rest on the first diamond", "mouse-move", x_of(1) + 7, edge_foot)
    time.sleep(.3)
    save("hover-first")
    step("drag it from the edge", "drag-xy", x_of(1) + 7, edge_foot, x_of(2) + 7, edge_foot, "--steps", 10)
    same(clip("Opens"), (1, 7, {"rotation.z": [1, 3]}), "the first key moves")
    # What was dragged is picked, so Delete takes it; the clip pressed again, Delete takes that.
    step("press the clip", "click-xy", x_of(5), edge_foot - 12)
    step("delete it", "press", "delete", "--class", "MotionTimelineView")
    session.wait_for_undo("Delete Opens")
    undo()
    step("click a diamond", "click-xy", x_of(2), edge_foot)
    step("delete what a click on it picks", "press", "delete", "--class", "MotionTimelineView")
    session.wait_for_undo("Delete Opens")
    undo()

    # A locked clip's keys stay, and a clip too short for both moves.
    locked, tiny = clip("Held"), clip("Tiny")
    step("drag a locked clip's key", "drag-xy", x_of(3), view["y"] + 200, x_of(4), view["y"] + 200, "--steps", 10)
    same(clip("Held"), locked, "locked")
    step("drag a short clip", "drag-xy", x_of(2.2), view["y"] + 217, x_of(3.2), view["y"] + 217, "--steps", 10)
    same(clip("Tiny"), (3, 3.4, tiny[2]), "the short clip moves")
    undo()

    # Longer: the still clip that filled the composition goes on filling it.
    band = view["y"] + 38
    step("drag the end out", "drag-xy", x_of(12) + 4, band, x_of(14) + 4, band, "--steps", 12)
    session.wait_for_undo("Change composition duration")
    save("longer")
    same(clip("Fills")[:2], (0, 14), "a still clip lasts to the new end")
    same(clip("Spins")[:2], (0, 12), "a keyed one ends where it did")
    undo()
    same(clip("Fills")[:2], (0, 12), "one step")
    # Typed in Properties, it does the same.
    step("choose nothing", "click-xy", x_of(14), body)
    step("open the duration", "click", "--component-name", "Composition duration", "--click-count", "2")
    field = next(node for node in nodes(app.find(componentName="Composition duration")) if node.get("class") == "juce::TextEditor")
    step("type a longer one", "fill", field["ref"], "16")
    step("enter it", "press", "Return")
    session.wait_for_undo("Change composition duration")
    same((clip("Fills")[:2], clip("Spins")[:2]), ((0, 16), (0, 12)), "typed, as dragged")
    print("Motion clip keys smoke passed")
