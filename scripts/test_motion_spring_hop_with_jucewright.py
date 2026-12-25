#!/usr/bin/env python3
"""Keys that spring and hop: chosen in the Graph, its menu, the Timeline and search, shaped by fields and by the dot."""
import json
import struct
import subprocess
import time
import xml.etree.ElementTree as ET
from PIL import Image
from jucewright_osci_browser.cli import parse_args
from jucewright_osci_browser.session import BrowserSession

session = BrowserSession(parse_args())
if session.build_app_requested:
    session.build_app()
if not session.find_jucewright():
    session.build_jucewright()
keep = session.keep_app
session.keep_app = False
session.launch_app("motion-spring-hop")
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
    return next((n for n in nodes(json.loads(command("snapshot", "--json", "--full"))) if predicate(n)), None)


def wait_undo(text):
    session.wait_for_undo(text)


def encoded(data):
    alphabet = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
    value = int.from_bytes(data, "little")
    return str(len(data)) + "." + "".join(alphabet[(value >> bit) & 63] for bit in range(0, len(data) * 8, 6))


# A 4 s clip that swings one way and then the other, and moves along in steps.
AUTHORED = {
    "position.x": [(0.5, -1, 1), (1.5, 0, 1), (3, 1, 1)],
    "position.y": [(0.5, 0, 1), (1.5, 0.4, 1), (3, 0, 1)],
    "rotation.z": [(0.5, -11, 0), (1.2, 11, 0), (2.4, -11, 0)],
}
root = ET.Element("motion-project", schema="1")
composition = ET.SubElement(root, "composition", name="Spring study", duration="4", bpm="120", fps="30")
asset = ET.SubElement(composition, "asset", id="1", name="Triangle.obj", extension=".obj")
asset.text = encoded(b"v -0.5 -0.5 0\nv 0.5 -0.5 0\nv 0 0.5 0\nf 1 2 3\n")
track = ET.SubElement(composition, "track", id="2", name="Row", kind="visual")
clip = ET.SubElement(track, "clip", id="3", asset="1", name="Clip", start="0", duration="4", offset="0", rate="1", timeBase="seconds", contentBpm="120")
for group, base in (("position", 0), ("rotation", 0), ("scale", 1)):
    for axis in "xyz":
        prop = ET.SubElement(clip, "property", name=f"{group}.{axis}", base=str(base))
        for t, v, kind in AUTHORED.get(f"{group}.{axis}", []):
            ET.SubElement(prop, "key", time=str(t), value=str(v), interpolation=str(kind))
for name, base in (("red", 1), ("green", 1), ("blue", 1), ("opacity", 100)):
    ET.SubElement(clip, "property", name=name, base=str(base))
ET.SubElement(composition, "camera", id="9", name="Camera")
xml = ET.tostring(root, encoding="utf-8")
project = session.artifact_dir / "spring-hop.osci-motion"
project.write_bytes(struct.pack("<II", 0x21324356, len(xml)) + xml + b"\0")
SPRING, HOP = "4", "5"


def saved(name):
    step("save", "press", "command + s", "--class", "MotionEditor")
    data = project.read_bytes()
    tree = ET.fromstring(data[8:8 + struct.unpack("<I", data[4:8])[0]]).find("composition")
    clip = next(c for c in tree.iter("clip") if c.get("id") == "3")
    return clip.find(f"property[@name='{name}']").findall("key")


def number(key, name):
    return round(float(key.get(name)), 6)


def check(label, actual, wanted):
    if actual != wanted:
        raise RuntimeError(f"{label}: {actual}, expected {wanted}")


def field(name):
    found = find(lambda n: n.get("name") == name and n.get("visible") is not False)
    return found.get("value") if found else None


def shot(name):
    step(name, "screenshot", "--file", session.artifact_dir / f"{name}.png")


def channel(name):
    step(f"show {name}", "click", "--name", f"Curve {name}", "--exact")
    step("frame", "press", "F", "--class", "MotionCurveEditor")


def select_all():
    step("select every key", "press", "command + a", "--class", "MotionCurveEditor")


def dot(name):
    """Where the gold dot is drawn in the window, from a picture of it."""
    shot(name)
    picture = Image.open(session.artifact_dir / f"{name}.png").convert("RGB")
    scale = picture.width / find(lambda n: n.get("class") == "MotionEditor")["bounds"]["w"]
    box = [round(v * scale) for v in (graph["x"] + 56, graph["y"] + 32, graph["x"] + graph["w"], graph["y"] + graph["h"])]
    gold = [(x, y) for y in range(box[1], box[3]) for x in range(box[0], box[2]) if all(abs(a - b) < 12 for a, b in zip(picture.getpixel((x, y)), (231, 188, 108)))]
    if len(gold) < 30:
        raise RuntimeError(f"{name}: no dot to drag ({len(gold)} gold pixels)")
    # The dashes are fainter; the dot is where most of it is.
    xs, ys = sorted(x for x, _ in gold), sorted(y for _, y in gold)
    return xs[len(xs) // 2] / scale, ys[len(ys) // 2] / scale


def drag(label, start, by):
    step(label, "drag-xy", round(start[0]), round(start[1]), round(start[0] + by[0]), round(start[1] + by[1]), "--steps", 10)


try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Spring study", "--timeout-ms", 60000)
    step("workspace", "resize-window", "--w", 1440, "--h", 900)
    step("fit timeline", "press", "F", "--class", "MotionTimelineView")
    step("select clip", "click", "--class", "MotionTimelineView", "--position", "300,64")
    step("open graph", "click", "--name", "Graph", "--class", "osci::TabBar::Tab", "--exact")
    graph = find(lambda n: n.get("class") == "MotionCurveEditor")["bounds"]

    # 1. Every key of a swing springs at one press, keeping its time and value.
    channel("Rotation Z")
    select_all()
    if find(lambda n: n.get("name") == "Hop interpolation" and n.get("visible")):
        raise RuntimeError("A rotation offers Hop")
    shot("before")
    step("spring", "click", "--name", "Spring interpolation", "--exact")
    wait_undo("Change key interpolation")
    now = saved("rotation.z")
    check("springs", [(number(k, "time"), number(k, "value"), k.get("interpolation")) for k in now], [(0.5, -11, SPRING), (1.2, 11, SPRING), (2.4, -11, SPRING)])
    # 2. The settings are for all of them at once, and undo together.
    check("Wobble starts at", field("Key wobble"), "25")
    step("wobble", "set-value", "--component-name", "Key wobble", "--exact", "45")
    wait_undo("Shape keys")
    step("settles in", "set-value", "--component-name", "Key settles in", "--exact", "0.7")
    check("wobbles", [(number(k, "wobble"), number(k, "settle")) for k in saved("rotation.z")], [(0.45, 0.7)] * 3)
    shot("springs")
    # 3. The dot on one key: up is more wobble, along is slower.
    plot = graph["w"] - 66
    step("pick a key", "press", "Escape", "--class", "MotionCurveEditor")
    x = 56 + (1.2 + 0.16) / 4.32 * plot
    # Its key is on the line of its value, which the first key's height gives.
    for y in range(40, graph["h"] - 10, 4):
        step("look for the key", "click", "--class", "MotionCurveEditor", "--position", f"{round(x)},{y}")
        if field("Key value") in ("11", "11.0"):
            break
    else:
        raise RuntimeError("Couldn't select the key at 1.2 s")
    at = dot("spring-dot")
    drag("shape the spring", at, (14, 12))
    wait_undo("Shape key")
    step("pointer away", "hover", 700, 300)
    dropped = dot("spring-shaped")
    # The view fits itself again around the lower peak, so only the time is the same.
    middle = saved("rotation.z")[1]
    if abs(dropped[0] - at[0] - 14) > 2 or dropped[1] <= at[1] or not 0.05 < number(middle, "wobble") < 0.4:
        raise RuntimeError(f"The dot went from {at} to {dropped}, with a wobble of {middle.get('wobble')}")
    check("the others keep theirs", [number(saved("rotation.z")[i], "wobble") for i in (0, 2)], [0.45, 0.45])
    step("undo shape", "click", "--name", "Undo", "--exact")
    check("undone", number(saved("rotation.z")[1], "wobble"), 0.45)

    # 4. Up and down hops; the dot at its top is its height.
    channel("Position Y")
    select_all()
    step("hop", "click", "--name", "Hop interpolation", "--exact")
    check("hops", [k.get("interpolation") for k in saved("position.y")], [HOP] * 3)
    check("sideways goes straight, and keeps doing so", [k.get("interpolation") for k in saved("position.x")], ["1"] * 3)
    shot("hops")
    step("height", "set-value", "--component-name", "Key hop height", "--exact", "50")
    check("heights", [number(k, "height") for k in saved("position.y")], [0.5] * 3)
    shot("hops-lower")

    # 5. The Timeline's key menu has them, Hop only where it is for.
    step("timeline", "click", "--name", "Timeline", "--class", "osci::TabBar::Tab", "--exact")
    step("show keys", "press", "U", "--class", "MotionTimelineView")
    step("motion path", "press", "P", "--class", "MotionCompositionView")
    shot("lanes")
    view = find(lambda n: n.get("class") == "MotionTimelineView")["bounds"]
    at = lambda time, lane: f"{round(187 + time / 4 * (view['w'] - 24 - 187))},{lane - view['y']}"
    step("a key's menu", "click", "--class", "MotionTimelineView", "--position", at(1.5, 738), "--button", "right")
    step("linear", "click", "--name", "Linear", "--role", "menuItem", "--exact")
    check("the Timeline's own menu", [k.get("interpolation") for k in saved("position.y")], [HOP, "1", HOP])
    step("the menu again", "click", "--class", "MotionTimelineView", "--position", at(1.5, 738), "--button", "right")
    step("hop there", "click", "--name", "Hop", "--role", "menuItem", "--exact")
    check("hop from the Timeline", [k.get("interpolation") for k in saved("position.y")], [HOP] * 3)
    step("a turn's menu", "click", "--class", "MotionTimelineView", "--position", at(1.2, 760), "--button", "right")
    if find(lambda n: n.get("name") == "Hop" and n.get("role") == "menuItem"):
        raise RuntimeError("The Timeline offers Hop for a rotation")
    step("spring there", "click", "--name", "Spring", "--role", "menuItem", "--exact")

    # 6. Search finds them by what they do, and does it to the keys selected.
    step("pick a key", "click", "--class", "MotionTimelineView", "--position", at(1.5, 738))
    for words, wanted in (("overshoot", SPRING), ("throw", HOP)):
        step("search " + words, "fill", "--class", "motion::ui::SearchField::Field", "--exact", words)
        time.sleep(0.6)
        step("do it", "press", "return", "--class", "motion::ui::SearchField::Field", "--exact")
        time.sleep(0.4)
        check(f"searched for {words}", saved("position.y")[1].get("interpolation"), wanted)
    print("Springs and hops from the Graph's bar, their fields for every key, the dot, undo, the Timeline and search passed.", flush=True)
finally:
    session.stop_app()
