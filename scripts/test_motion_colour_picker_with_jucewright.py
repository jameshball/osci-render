#!/usr/bin/env python3
"""The Colour row's swatch opens a picker: dragging in it changes red, green
and blue together as one undo step, and the swatch follows. Cmd+S pressed in
the picker saves and leaves it open; Cmd+Z closes it and undoes, as a click
on Undo does."""
import colorsys
import json
import struct
import subprocess
import xml.etree.ElementTree as ET

from jucewright_osci_browser.cli import parse_args
from jucewright_osci_browser.session import BrowserSession


session = BrowserSession(parse_args())
if not session.find_jucewright():
    session.build_jucewright()
keep = session.keep_app
session.keep_app = False
session.launch_app("colour-picker")
session.keep_app = keep


def command(*args):
    return subprocess.check_output(session.cli(*[str(arg) for arg in args]), text=True)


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


def find(predicate):
    return next((n for n in nodes(json.loads(command("snapshot", "--json", "--full"))) if predicate(n)), None)


def box(node):
    bounds = node["bounds"]
    return bounds["x"], bounds["y"], bounds.get("w", bounds.get("width")), bounds.get("h", bounds.get("height"))


def encoded(data):
    alphabet = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
    value = int.from_bytes(data, "little")
    return str(len(data)) + "." + "".join(alphabet[(value >> bit) & 63] for bit in range(0, len(data) * 8, 6))


root = ET.Element("motion-project", schema="1")
composition = ET.SubElement(root, "composition", name="Colour study", duration="8", bpm="120", fps="30")
asset = ET.SubElement(composition, "asset", id="1", name="Swatch triangle.obj", extension=".obj")
asset.text = encoded(b"v -0.5 -0.5 0\nv 0.5 -0.5 0\nv 0 0.5 0\nf 1 2 3\n")
track = ET.SubElement(composition, "track", id="2", name="Shape", kind="visual")
clip = ET.SubElement(track, "clip", id="3", asset="1", name="Shape", start="0", duration="8", offset="0", rate="1",
                     timeBase="seconds", contentBpm="120")
# Saved as an earlier osci-motion did, in red, green and blue: opened, it is
# hue, saturation and brightness.
for name, base in (("red", 0.2), ("green", 1), ("blue", 0.35)):
    ET.SubElement(clip, "property", name=name, base=str(base))
xml = ET.tostring(root, encoding="utf-8")
project = session.artifact_dir / "colour.osci-motion"
project.write_bytes(struct.pack("<II", 0x21324356, len(xml)) + xml + b"\0")


def picker_open():
    found = find(lambda n: n.get("componentName") == "Colour picker")
    return found is not None and found.get("visible", True)


def saved_colour(*target):
    # The keys go where the keyboard is: the picker's own field while it is
    # open, as a real key press would.
    step("save", "press", "command + s", *(target or ("--class", "MotionEditor")))
    data = project.read_bytes()
    tree = ET.fromstring(data[8:8 + struct.unpack("<I", data[4:8])[0]]).find("composition")
    saved = next(c for c in tree.iter("clip") if c.get("id") == "3")
    # Saved as hue, saturation and brightness; read back as red, green and blue.
    def value(name, default):
        found = saved.find(f"property[@name='{name}']")
        return float(found.get("base")) if found is not None else default
    rgb = colorsys.hsv_to_rgb((value("colour.hue", 0) / 360) % 1, value("colour.saturation", 0) / 100, value("colour.brightness", 100) / 100)
    return [round(channel, 3) for channel in rgb]


try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Colour study", "--timeout-ms", 60000)
    step("workspace", "resize-window", "--w", 1440, "--h", 900)
    step("select clip", "click", "--class", "MotionTimelineView", "--position", "264,64")
    command("wait-for-locator", "--name", "Colour swatch", "--exact")
    step("swatch", "screenshot", "--file", session.artifact_dir / "colour-swatch.png", "--scale", 2)
    step("open picker", "click", "--name", "Colour swatch", "--exact")
    command("wait-for-locator", "--name", "Colour picker", "--exact")
    step("picker", "screenshot", "--file", session.artifact_dir / "colour-picker.png", "--scale", 2)
    x, y, w, h = box(find(lambda n: n.get("componentName") == "Colour picker"))
    # The picker is a popover in a window of its own: its bounds, and the
    # drags, are in that window's coordinates.
    picker_window = next(w["id"] for w in json.loads(command("windows"))["windows"] if w["id"] != "root")
    # Hue strip: blue (two thirds along). Square: full saturation and brightness.
    strip_y = y + 10 + 136 + 10 + 6
    step("pick hue", "drag-xy", x + 10 + 100, strip_y, x + 10 + round(200 * 2 / 3), strip_y, "--steps", 8, "--target", picker_window)
    session.wait_for_undo("Change colour")
    step("pick saturation", "drag-xy", x + 10 + 100, y + 10 + 68, x + 10 + 199, y + 11, "--steps", 8, "--target", picker_window)
    step("picked", "screenshot", "--file", session.artifact_dir / "colour-picked.png", "--scale", 2)
    in_picker = ("--name", "Colour hex", "--exact", "--class", "juce::TextEditor")
    red, green, blue = saved_colour(*in_picker)
    assert blue > 0.95 and red < 0.1 and green < 0.1, (red, green, blue)
    assert picker_open(), "saving closed the colour picker"
    # One undo step per drag: undoing the saturation drag keeps the hue.
    # Cmd+Z in the picker (nothing typed in its field) closes it and undoes.
    step("undo saturation", "press", "command + z", *in_picker)
    session.wait_for_undo("Change colour")
    assert not picker_open(), "Cmd+Z left the colour picker open"
    red, green, blue = saved_colour()
    assert blue > red and blue > green, (red, green, blue)
    # A click on Undo with the picker open closes it and undoes too.
    step("reopen picker", "click", "--name", "Colour swatch", "--exact")
    command("wait-for-locator", "--name", "Colour picker", "--exact")
    step("undo hue", "click", "--name", "Undo", "--exact")
    assert saved_colour() == [0.2, 1.0, 0.35]
    print("Motion colour picker passed", flush=True)
finally:
    session.stop_app()
