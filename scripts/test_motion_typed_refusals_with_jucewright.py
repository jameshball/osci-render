#!/usr/bin/env python3
"""A number or time that can't be used stays in its box with why beside it, one out of range goes to the
nearest and says so, and a duration shorter than its clips asks before it trims them."""
import json
import struct
import time
import xml.etree.ElementTree as ET
from jucewright_osci_browser.driver import Driver, nodes

app = Driver.start("motion-typed-refusals")
session, command, step, save = app.session, app.command, app.step, app.save
EDITOR = "juce::TextEditor"

project = app.make({"name": "Refusals", "duration": 24, "bpm": 120, "sampleRate": 192000, "objects": [
    {"name": "Early", "generator": "rose", "track": "First", "start": 0, "duration": 8,
     "effects": [{"type": "bulge", "keys": {"bulge": [[2, .1], [5, .5]]}}]},
    {"name": "Long", "generator": "star", "track": "Second", "start": 4, "duration": 18},
    {"name": "Late", "generator": "ring", "track": "Third", "start": 17, "duration": 4}]}, "refusals")

# A clip that would be deleted, and one kept by its track's lock.
other = app.make({"name": "Locked", "duration": 20, "bpm": 120, "sampleRate": 192000, "objects": [
    {"name": "Solo", "generator": "star", "track": "Open", "start": 12, "duration": 4},
    {"name": "Held", "generator": "ring", "track": "Backing", "start": 1, "duration": 8}]}, "locked")
data = other.read_bytes()
tree = ET.fromstring(data[8:8 + struct.unpack("<I", data[4:8])[0]])
next(track for track in tree.iter("track") if track.get("name") == "Backing").set("locked", "1")
text = ET.tostring(tree, encoding="utf-8")
other.write_bytes(data[:4] + struct.pack("<I", len(text)) + text + b"\0")


def saved():
    step("save", "press", "command + s", "--class", "MotionEditor")
    time.sleep(.5)
    data = project.read_bytes()
    return ET.fromstring(data[8:8 + struct.unpack("<I", data[4:8])[0]])


def duration():
    return round(float(saved().find("composition").get("duration")), 3)


def shown(node):
    return node is not None and node.get("visible") is not False


def field(name):
    boxes = {"motion::ui::ScrubField", "motion::ui::TypedLabel", "motion::ui::TypedCombo"}
    # What is typed in is deeper than a snapshot usually goes.
    tree = nodes(json.loads(command("snapshot", "--json", "--full", "--depth", 64)))
    found = [node for node in tree if node.get("componentName") == name and shown(node) and node.get("class") in boxes]
    if not found:
        raise RuntimeError("No box called " + name)
    return found[0]


def typing(name):
    """The text being edited in a box, or None."""
    return next((node for node in nodes(field(name)) if node.get("class") == EDITOR and shown(node)), None)


def value_of(name):
    return typing(name).get("value")


def message():
    found = next((node for node in app.find_all(componentName="Field message") if shown(node)), None)
    return found.get("name") if found is not None else None


def says(words):
    app.expect(f"It should say {words!r}, not {message()!r}", lambda: message() == words)


def silent(why):
    app.expect(f"{why}: it still says {message()!r}", lambda: message() is None)


def enter(name, text, key="Return"):
    if typing(name) is None:
        step("open " + name, "click", field(name)["ref"], "--click-count", "2")
    step(f"type {text!r}", "fill", typing(name)["ref"], text)
    step("enter it", "press", key)


def enter_rate(text):
    """Into the frame rate's list, whose text is a label in it: the rest of it opens the list."""
    label = next(node for node in nodes(field("Composition frame rate")) if node.get("class") == "motion::ui::TypedLabel")
    step("open the frame rate", "click", label["ref"])
    step("all of it", "press", "command + a")
    for letter in text:
        step(f"type {letter}", "press", letter)
    step("enter it", "press", "Return")


def kept(name, text):
    editor = typing(name)
    if editor is None or editor.get("value") != text:
        raise RuntimeError(f"{name} keeps {text!r} to be put right, not {editor and editor.get('value')!r}")


def closed(name):
    app.expect(name + " is no longer being typed in", lambda: typing(name) is None)


def picture(name):
    # Once what slides has.
    time.sleep(.5)
    save(name, 2)


def pick(row, seconds):
    view = app.find(**{"class": "MotionTimelineView"})["bounds"]
    step("pick a clip", "click-xy", view["x"] + 184 + round(seconds * pixels), view["y"] + 57 + 32 * row)


def pick_nothing():
    view = app.find(**{"class": "MotionTimelineView"})["bounds"]
    step("pick nothing", "click-xy", view["x"] + 184 + round(1 * pixels), view["y"] + 57 + 32 * 2)
    app.expect("The composition's settings show", lambda: any(shown(node) for node in app.find_all(componentName="Composition duration")))


with app:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Refusals", "--timeout-ms", 60000)
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    timeline = app.find(**{"class": "MotionTimelineView"})["bounds"]
    pixels = 70
    save("opened")

    # Duration asks, and waits for its answer.
    pick_nothing()
    enter("Composition duration", "16")
    says("2 clips run past 16.000s, 1 would be deleted")
    kept("Composition duration", "16")
    picture("duration-deletes")
    if duration() != 24:
        raise RuntimeError("Asking changes nothing")
    step("the same again", "press", "Return")
    says("2 clips run past 16.000s, 1 would be deleted")
    step("keep the old length", "click", "--name", "Keep 24.000s", "--exact")
    silent("Kept")
    closed("Composition duration")
    enter("Composition duration", "20,5")
    says("2 clips run past 20.500s")
    picture("duration")
    enter("Composition duration", "a while")
    says("Type a length, like 24.000s")
    kept("Composition duration", "a while")
    step("give up", "press", "Escape")
    silent("Escape")
    enter("Composition duration", "16")
    says("2 clips run past 16.000s, 1 would be deleted")
    # Tab goes to its answers.
    step("to the answers", "press", "Tab")
    step("trim", "press", "Return")
    session.wait_for_undo("Trim to 16.000s")
    silent("Trimmed")
    state = saved()
    if {clip.get("name") for clip in state.iter("clip")} != {"Early", "Long"}:
        raise RuntimeError("The clip that started later is deleted, as it said")
    step("undo", "press", "cmd+z", "--class", "MotionTimelineView")
    enter("Composition duration", "30")
    session.wait_for_undo("Change composition duration")
    silent("A longer one")
    enter("Composition duration", "21,5")
    says("Long runs past 21.500s")
    step("undo", "press", "cmd+z", "--class", "MotionTimelineView")
    silent("Undone, it no longer asks")
    closed("Composition duration")
    if duration() != 24:
        raise RuntimeError("One step back")
    enter("Composition duration", "10")
    says("2 clips run past 10.000s, 1 would be deleted")
    pick(0, 2)
    silent("Something else selected")
    pick_nothing()
    enter_rate("5000")
    says("240 fps is the most")
    picture("frame-rate")
    step("undo", "press", "cmd+z", "--class", "MotionTimelineView")
    enter_rate("fast")
    says("Type a rate, like 23.976")
    picture("frame-rate-nonsense")
    step("give up", "press", "Escape")
    silent("Escape")

    # A property: kept, calmed as it is put right, taken, and given up elsewhere.
    pick(0, 2)
    enter("scale.x", "abc")
    says("Type a number, like 8.5")
    kept("scale.x", "abc")
    picture("scale")
    step("Tab stays", "press", "Tab")
    kept("scale.x", "abc")
    says("Type a number, like 8.5")
    enter("scale.x", "1,500")
    says("Type 1500 or 1.5")
    enter("scale.x", "1,5")
    silent("Taken")
    if field("scale.x").get("value") != "1.500":
        raise RuntimeError("1,5 is one and a half")
    step("undo", "press", "cmd+z", "--class", "MotionTimelineView")
    enter("scale.x", "abc")
    says("Type a number, like 8.5")
    step("press elsewhere", "click", field("rotation.x")["ref"])
    silent("Left with something that can't be read")
    closed("scale.x")
    enter("opacity", "500")
    says("100% is the most")
    closed("opacity")
    picture("opacity")
    enter("opacity", "-3")
    says("0% is the least")
    app.expect("It goes by itself", lambda: message() is None, 7)
    step("undo", "press", "cmd+z", "--class", "MotionTimelineView")
    step("an arrow key says nothing", "press", "Up", "--component-name", "opacity")
    silent("Arrow keys")

    # A clip's timing, one that can't be read and one the clips can't have.
    enter("Clip speed", "0")
    says("Type a speed above 0, up to 1000")
    enter("Clip speed", "quick")
    says("Type a number, like 1.5")
    step("give up", "press", "Escape")
    enter("Clip start", "soon")
    says("Type a time, like 1.000s")
    picture("clip-timing")
    step("give up", "press", "Escape")
    silent("Escape")

    # The transport has no room under it: just above.
    enter("Project tempo", "5000")
    says("Type a tempo from 1 to 1000 BPM")
    kept("Project tempo", "5000")
    picture("tempo")
    step("give up", "press", "Escape")
    silent("Escape")
    enter("Project tempo", "120,5 BPM")
    session.wait_for_undo("Change tempo")
    step("undo", "press", "cmd+z", "--class", "MotionTimelineView")
    enter("Timeline position", "nowhere")
    says("Type a time from 0.000s to 24.000s")
    picture("position")
    enter("Timeline position", "2,5")
    silent("Taken")
    command("wait-for-locator", "--name", "2.500s", "--class", "motion::ui::TypedLabel", "--exact")

    # An effect's field, and the last field of the panel scrolled into view.
    pick(0, 2)
    enter("Effect bulge", "wide")
    app.expect("An effect's field says so", lambda: (message() or "").startswith("Type a number, like"))
    picture("effect")
    step("give up", "press", "Escape")
    silent("Escape")
    step("select the Scope", "click", "--name", "Scope settings", "--exact")
    enter("persistence", "9999")
    app.expect("A scope setting says its most", lambda: (message() or "").endswith("is the most"))
    picture("scope-most")
    step("undo", "press", "cmd+z", "--class", "MotionTimelineView")
    enter("persistence", "abc")
    app.expect("A scope setting says so", lambda: (message() or "").startswith("Type a number, like"))
    picture("scope")
    step("give up", "press", "Escape")

    # The narrowest panel.
    step("modulators", "click", "--name", "Modulators", "--class", "osci::TabBar::Tab", "--exact")
    step("add a modulator", "click", "--name", "Add modulator", "--exact")
    step("an LFO", "click", "--name", "LFO", "--role", "menuItem", "--exact")
    session.wait_for_undo("Add modulator")
    enter("Modulator rate", "quick")
    app.expect("A modulator's setting says so", lambda: (message() or "").startswith("Type a number, like"))
    picture("modulator")
    step("give up", "press", "Escape")
    silent("Escape")

    # The smallest window, narrower and lower.
    step("smallest window", "resize-window", "--w", 1100, "--h", 700)
    view = app.find(**{"class": "MotionTimelineView"})["bounds"]
    save("smallest")
    pick(0, 1)
    last = [node for node in app.find_all(**{"class": "motion::ui::ScrubField"}) if shown(node) and node.get("bounds", {}).get("x", 0) > 700][-1]["componentName"]
    enter(last, "abc")
    app.expect("The last field says so", lambda: message() is not None)
    picture("bottom")
    where = next(node for node in app.find_all(componentName="Field message") if shown(node))["bounds"]
    if where["y"] + where["h"] > view["y"]:
        raise RuntimeError(f"The message is scrolled into view: {where}, over {view}")
    step("give up", "press", "Escape")
    enter("scale.z", "abc")
    picture("smallest-scale")
    step("give up", "press", "Escape")
    pick_nothing()
    enter("Composition duration", "16")
    says("2 clips run past 16.000s, 1 would be deleted")
    picture("smallest-duration")
    step("keep the old length", "click", "--name", "Keep 24.000s", "--exact")
    enter("Project tempo", "5000")
    says("Type a tempo from 1 to 1000 BPM")
    picture("smallest-tempo")
    step("give up", "press", "Escape")

    # Another project opens over a question.
    enter("Composition duration", "16")
    says("2 clips run past 16.000s, 1 would be deleted")
    saved()
    session.open_project(other)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Locked", "--timeout-ms", 60000)
    silent("Another project")
    closed("Composition duration")
    enter("Composition duration", "10")
    says("Solo is past 10.000s and would be deleted")
    picture("duration-all-deleted")
    enter("Composition duration", "8")
    says("2 clips run past 8.000s. Unlock Backing to trim them")
    kept("Composition duration", "8")
    picture("duration-locked")
    step("give up", "press", "Escape")
    silent("Escape")

    # A popover and a sheet: over what is there.
    step("a canvas of one's own", "select-option", "--component-name", "Composition canvas", "--text", "Custom...")
    enter("Video width", "wide")
    app.expect("The canvas says so", lambda: (message() or "").startswith("Type a number, like"))
    # A window of its own.
    time.sleep(.5)
    window = json.loads(command("windows", "--json"))["windows"][-1]
    command("screenshot", "--target", window["id"], "--file", session.artifact_dir / "canvas.png", "--scale", 2)
    step("give up", "press", "Escape")
    silent("Escape")
    step("close it", "press", "Escape")
    step("open file menu", "click", "--name", "File", "--exact", "--role", "menuItem")
    step("open export video", "click", "--name", "Export video...", "--exact")
    command("wait-for-locator", "--name", "Video audio", "--exact")
    enter("Video quality", "best")
    app.expect("Quality says so", lambda: (message() or "").startswith("Type a number, like"))
    picture("export-quality")
    enter("Video quality", "400")
    app.expect("Quality says its most", lambda: (message() or "").endswith("is the most"))
    picture("export-quality-most")
    print("PASS")
