#!/usr/bin/env python3
"""Shared modulators, routing, property links and spatial motion modes through the real workspace."""
import json
import math
import struct
import subprocess
import time
import wave
import xml.etree.ElementTree as ET
from jucewright_osci_browser.cli import parse_args
from jucewright_osci_browser.session import BrowserSession

session = BrowserSession(parse_args())
if session.build_app_requested:
    session.build_app()
if not session.find_jucewright():
    session.build_jucewright()
keep = session.keep_app
session.keep_app = False
session.launch_app("motion-modulators")
session.keep_app = keep


def command(*args):
    return subprocess.run(session.cli(*args), capture_output=True, text=True, check=True).stdout


def step(label, *args):
    if not session.run_step(label, session.cli(*args)):
        raise RuntimeError(label)


def wait_undo(text):
    session.wait_for_undo(text, 20.0)


def encoded(data):
    alphabet = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
    value = int.from_bytes(data, "little")
    return str(len(data)) + "." + "".join(alphabet[(value >> bit) & 63] for bit in range(0, len(data) * 8, 6))


root = ET.Element("motion-project", schema="1")
composition = ET.SubElement(root, "composition", name="Modulator study", duration="8", bpm="120", fps="30")
asset = ET.SubElement(composition, "asset", id="1", name="Triangle.obj", extension=".obj")
asset.text = encoded(b"v -0.5 -0.5 0\nv 0.5 -0.5 0\nv 0 0.5 0\nf 1 2 3\n")
for track_id, clip_id, name in ((2, 3, "Leader"), (4, 5, "Follower")):
    track = ET.SubElement(composition, "track", id=str(track_id), name=f"Row {track_id}", kind="visual")
    clip = ET.SubElement(track, "clip", id=str(clip_id), asset="1", name=name, start="0", duration="8",
                         offset="0", rate="1", timeBase="seconds", contentBpm="120")
    for group, base in (("position", 0), ("rotation", 0), ("scale", 1)):
        for axis in "xyz":
            prop = ET.SubElement(clip, "property", name=f"{group}.{axis}", base=str(base))
            if clip_id == 3 and group == "position" and axis == "x":
                for t, v in ((0, -0.5), (4, 0.5)):
                    ET.SubElement(prop, "key", time=str(t), value=str(v), interpolation="1", **{"in": "0", "out": "0"})
    for prop, base in (("red", 1), ("green", 1), ("blue", 1), ("opacity", 100)):
        ET.SubElement(clip, "property", name=prop, base=str(base))
ET.SubElement(composition, "camera", id="9", name="Camera")
xml = ET.tostring(root, encoding="utf-8")
project = session.artifact_dir / "modulators.osci-motion"
project.write_bytes(struct.pack("<II", 0x21324356, len(xml)) + xml + b"\0")


def saved():
    step("save", "press", "command + s", "--class", "MotionEditor")
    data = project.read_bytes()
    return ET.fromstring(data[8:8 + struct.unpack("<I", data[4:8])[0]]).find("composition")


def clip_property(tree, clip_id, name):
    clip = next(c for c in tree.iter("clip") if c.get("id") == str(clip_id))
    return clip, clip.find(f"property[@name='{name}']")


try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Modulator study", "--timeout-ms", 60000)
    step("workspace", "resize-window", "--w", 1440, "--h", 900)
    # A shared LFO, edited in the library.
    step("modulator tab", "click", "--name", "Modulators", "--class", "osci::TabBar::Tab", "--exact")
    step("add modulator", "click", "--name", "Add modulator", "--exact")
    step("an LFO", "click", "--name", "LFO", "--role", "menuItem", "--exact")
    wait_undo("Add modulator")
    step("saw", "click", "--name", "Shape Saw", "--exact")
    step("rate", "set-value", "--name", "Modulator rate", "2")
    wait_undo("Change modulator")
    step("library", "screenshot", "--file", session.artifact_dir / "library.png")
    # Route it into the leader's position y from the graph column.
    step("select leader", "click", "--class", "MotionTimelineView", "--position", "314,64")
    step("graph", "click", "--name", "Graph", "--class", "osci::TabBar::Tab", "--exact")
    step("taller graph", "drag", "--name", "Resize timeline", "--class", "osci::PanelDivider", "--exact", "--position", "20,3", "--dx", 0, "--dy", -220)
    step("all channels", "click", "--name", "Animated channels only", "--exact")
    step("choose position y", "click", "--name", "Curve Position Y", "--exact")
    # Dragging the LFO's card onto the Y field in Properties routes it there.
    tree = json.loads(command("snapshot", "--json", "--full"))
    def first(value, predicate):
        if isinstance(value, dict):
            if predicate(value):
                return value
            value = list(value.values())
        if isinstance(value, list):
            for child in value:
                found = first(child, predicate)
                if found is not None:
                    return found
        return None
    card = first(tree, lambda node: str(node.get("class", "")).endswith("Card") and node.get("componentName") == "LFO 1")["bounds"]
    # Transform follows the clip's timing in Properties, so on a short panel
    # Y may still be below the fold: scroll it into view.
    inspector = first(tree, lambda node: node.get("class") == "MotionPropertyInspector")["bounds"]
    field = first(tree, lambda node: node.get("componentName") == "position.y" and "ScrubField" in str(node.get("class", "")))["bounds"]
    for _ in range(30):
        if inspector["y"] + 40 <= field["y"] and field["y"] + field["h"] <= inspector["y"] + inspector["h"] - 10:
            break
        step("scroll properties", "wheel", inspector["x"] + inspector["w"] // 2, inspector["y"] + inspector["h"] // 2, "--dy", "-0.2" if field["y"] > inspector["y"] else "0.2")
        tree = json.loads(command("snapshot", "--json", "--full"))
        field = first(tree, lambda node: node.get("componentName") == "position.y" and "ScrubField" in str(node.get("class", "")))["bounds"]
    step("route lfo by dragging", "drag-xy", card["x"] + 30, card["y"] + card["h"] // 2, field["x"] + field["w"] // 2, field["y"] + field["h"] // 2, "--steps", 20)
    wait_undo("Route modulator")
    step("route amount", "set-value", "--name", "Route amount LFO 1", "0.4")
    wait_undo("Change route")
    # Link the follower's position x to the leader's, delayed by half a second.
    step("timeline for follower", "click", "--name", "Timeline", "--class", "osci::TabBar::Tab", "--exact")
    step("select follower", "click", "--class", "MotionTimelineView", "--position", "314,96")
    step("graph for follower", "click", "--name", "Graph", "--class", "osci::TabBar::Tab", "--exact")
    step("choose position x", "click", "--name", "Curve Position X", "--exact")
    step("link menu", "click", "--name", "Link property", "--exact")
    step("leader submenu", "click", "--name", "Leader", "--role", "menuItem", "--exact")
    step("link leader x", "click", "--name", "Position X", "--role", "menuItem", "--exact")
    wait_undo("Link property")
    step("link delay", "set-value", "--name", "Link delay", "0.5")
    step("graph routing", "screenshot", "--file", session.artifact_dir / "routing.png")
    tree = saved()
    modulator = tree.find("modulator")
    assert modulator is not None and modulator.get("waveform") == "2" and float(modulator.get("rateHz")) == 2, ET.tostring(modulator)
    route = tree.find("route")
    assert route is not None and route.get("target") == "3" and route.get("property") == "position.y" and float(route.get("amount")) == 0.4, ET.tostring(route)
    _, linked = clip_property(tree, 5, "position.x")
    link = linked.find("link")
    assert link is not None and link.get("source") == "3" and link.get("property") == "position.x" and float(link.get("delay")) == 0.5, ET.tostring(linked)
    # A spatial path for the leader, from the inspector's Position row.
    step("timeline for leader", "click", "--name", "Timeline", "--class", "osci::TabBar::Tab", "--exact")
    step("select leader again", "click", "--class", "MotionTimelineView", "--position", "314,64")
    step("spatial path", "click", "--name", "Spatial path", "--exact")
    wait_undo("Use spatial path")
    clip, _ = clip_property(saved(), 3, "position.x")
    assert clip.get("spatialPath") == "1", clip.attrib
    _, y = clip_property(saved(), 3, "position.y")
    assert len(y.findall("key")) == 2, "enabling the path keys every axis at the shared times"
    # The Position row's modulation chip opens the axis that is driven: the LFO routes into Y.
    step("modulate position", "click", "--name", "Modulate position", "--exact")
    command("wait-for-locator", "--name", "Curve Position Y", "--role", "listItem", "--selected", "--exact", "--timeout-ms", 5000)
    command("wait-for-locator", "--name", "Route amount LFO 1", "--exact", "--timeout-ms", 5000)
    step("modulate screenshot", "screenshot", "--file", session.artifact_dir / "modulate.png")
    # Deleting the modulator removes its route; undo restores both.
    step("modulator tab again", "click", "--name", "Modulators", "--class", "osci::TabBar::Tab", "--exact")
    step("delete modulator", "click", "--name", "Delete modulator", "--exact")
    wait_undo("Delete modulator")
    tree = saved()
    assert tree.find("modulator") is None and tree.find("route") is None
    step("undo delete", "click", "--name", "Undo", "--exact")
    tree = saved()
    assert tree.find("modulator") is not None and tree.find("route") is not None
    # From the Graph's Routing column: a new random modulator driving the
    # leader's Z, its settings then shown; then the LFO it already has, on X.
    step("choose position z", "click", "--name", "Curve Position Z", "--exact")
    step("routing empty", "screenshot", "--file", session.artifact_dir / "routing-empty.png")
    step("modulate menu", "click", "--name", "Modulate property", "--exact")
    step("menu screenshot", "screenshot", "--file", session.artifact_dir / "modulate-menu.png")
    step("new random", "click", "--name", "New random", "--role", "menuItem", "--exact")
    wait_undo("Route new modulator")
    command("wait-for-locator", "--name", "Route amount Random 1", "--exact", "--timeout-ms", 5000)
    step("new random screenshot", "screenshot", "--file", session.artifact_dir / "modulate-new.png")
    step("choose position x again", "click", "--name", "Curve Position X", "--exact")
    step("modulate menu again", "click", "--name", "Modulate property", "--exact")
    step("existing lfo", "click", "--name", "LFO 1", "--role", "menuItem", "--exact")
    wait_undo("Route modulator")
    tree = saved()
    made = next(m for m in tree.iter("modulator") if m.get("name") == "Random 1")
    assert made.get("waveform") == "4", ET.tostring(made)
    routes = {(r.get("modulator"), r.get("property")): r for r in tree.iter("route")}
    assert (made.get("id"), "position.z") in routes and float(routes[(made.get("id"), "position.z")].get("amount")) > 0, routes.keys()
    lfo = next(m for m in tree.iter("modulator") if m.get("name") == "LFO 1")
    assert (lfo.get("id"), "position.x") in routes and (lfo.get("id"), "position.y") in routes, routes.keys()
    # The random one becomes a loudness that follows the bass, renamed for it.
    step("modulator tab for bands", "click", "--name", "Modulators", "--class", "osci::TabBar::Tab", "--exact")
    step("random card", "click", "--name", "Random 1", "--exact")
    step("loudness shape", "click", "--name", "Shape Music", "--exact")
    wait_undo("Change modulator")
    tree = json.loads(command("snapshot", "--json", "--full"))
    bands = first(tree, lambda node: node.get("componentName") == "Soundtrack band")["bounds"]
    step("bass band", "click-xy", bands["x"] + bands["w"] * 3 // 8, bands["y"] + bands["h"] // 2)
    command("wait-for-locator", "--name", "Bass 1", "--exact", "--timeout-ms", 5000)
    library = first(json.loads(command("snapshot", "--json", "--full")), lambda node: node.get("class") == "MotionModulatorLibrary")["bounds"]
    step("scroll to bands", "wheel", library["x"] + library["w"] // 2, library["y"] + library["h"] // 2, "--dy", "-0.6")
    step("bands screenshot", "screenshot", "--file", session.artifact_dir / "bands.png")
    tree = saved()
    bass = next(m for m in tree.iter("modulator") if m.get("name") == "Bass 1")
    assert bass.get("waveform") == "6" and bass.get("band") == "1", ET.tostring(bass)
    # The same modulator on the music's hits, renamed for that too.
    follows = first(json.loads(command("snapshot", "--json", "--full")), lambda node: node.get("componentName") == "Music follows")["bounds"]
    step("on its hits", "click-xy", follows["x"] + follows["w"] // 2, follows["y"] + follows["h"] // 2)
    command("wait-for-locator", "--name", "Bass hits 1", "--exact", "--timeout-ms", 5000)
    step("less sensitive", "set-value", "--component-name", "Hit sensitivity", "--exact", "30")
    step("hits screenshot", "screenshot", "--file", session.artifact_dir / "hits.png", "--scale", "2")
    hits = next(m for m in saved().iter("modulator") if m.get("name") == "Bass hits 1")
    assert hits.get("hits") == "1" and hits.get("sensitivity") == "30", ET.tostring(hits)
    # Its shape is pulled about: the start back before the hit, the top out to
    # hold, and one number shows whichever was touched last.
    def shaped():
        return next(m for m in saved().iter("modulator") if m.get("name") == "Bass hits 1")

    def handle(name):
        return first(json.loads(command("snapshot", "--json", "--full")), lambda node: node.get("componentName") == name and node.get("visible", True))["bounds"]

    def pull(name, dx):
        at = handle(name)
        x, y = at["x"] + at["w"] // 2, at["y"] + at["h"] // 2
        step("pull " + name, "drag-xy", x, y, x + dx, y)

    pull("Hit rise handle", -30)
    rise = float(shaped().get("rise"))
    assert .05 < rise < .2, rise
    pull("Hit hold handle", 25)
    assert .05 < float(shaped().get("hold")) < .15, ET.tostring(shaped())
    step("typed", "set-value", "--component-name", "Hit hold", "--exact", "0.09")
    step("the same height", "click", "--component-name", "Every hit the same height", "--exact")
    step("shaped screenshot", "screenshot", "--file", session.artifact_dir / "hit-shape.png", "--scale", "2")
    now = shaped()
    assert float(now.get("hold")) == .09 and now.get("even") == "1" and float(now.get("rise")) == rise, ET.tostring(now)
    # And stepping on at each: no Fall, and nothing falls. The panel has
    # scrolled to what was clicked.
    follows = handle("Music follows")
    step("steps", "click-xy", follows["x"] + follows["w"] * 5 // 6, follows["y"] + follows["h"] // 2)
    command("wait-for-locator", "--name", "Bass steps 1", "--exact", "--timeout-ms", 5000)
    now = json.loads(command("snapshot", "--json", "--full"))
    assert first(now, lambda node: node.get("componentName") == "Hit sensitivity" and node.get("visible", True)), "Steps have a sensitivity"
    assert not first(now, lambda node: node.get("componentName") == "Hit fall" and node.get("visible", True)), "Steps don't fall"
    pull("Step settles in handle", -120)
    step("steps screenshot", "screenshot", "--file", session.artifact_dir / "steps.png", "--scale", "2")
    steps = next(m for m in saved().iter("modulator") if m.get("name") == "Bass steps 1")
    assert steps.get("hits") == "1" and steps.get("steps") == "1" and float(steps.get("settle")) == 0, ET.tostring(steps)
    # With one sound there is nothing to choose; with two, it can listen to
    # either by itself, and is named for it.
    for name, pitch in (("Drums", 60), ("Voice", 330)):
        with wave.open(str(session.artifact_dir / f"{name}.wav"), "wb") as sound:
            sound.setparams((1, 2, 24000, 48000, "NONE", ""))
            sound.writeframes(b"".join(struct.pack("<h", int(12000 * math.sin(2 * math.pi * pitch * n / 24000))) for n in range(48000)))
    listens = lambda: first(json.loads(command("snapshot", "--json", "--full")), lambda node: node.get("componentName") == "Listens to" and node.get("visible", True))
    step("one sound", "drop-files", "--file", session.artifact_dir / "Drums.wav", "--class", "MotionEditor", "--exact")
    wait_undo("Import audio")
    step("back to modulators", "click", "--name", "Modulators")
    assert not listens(), "One sound leaves nothing to choose"
    step("two sounds", "drop-files", "--file", session.artifact_dir / "Voice.wav", "--class", "MotionEditor", "--exact")
    wait_undo("Import audio")
    step("modulators again", "click", "--name", "Modulators")
    command("wait-for-locator", "--component-name", "Listens to", "--exact", "--timeout-ms", 5000)
    voice = next(t for t in saved().iter("track") if t.get("kind") == "audio" and "Voice" in t.find("clip").get("name"))
    step("listen to the voice", "select-option", "--name", "Listens to", "--class", "juce::ComboBox", "--exact", "--text", voice.get("name"))
    command("wait-for-locator", "--name", "Voice", "--exact", "--timeout-ms", 5000)
    step("listening screenshot", "screenshot", "--file", session.artifact_dir / "listening.png", "--scale", "2")
    listening = next(m for m in saved().iter("modulator") if m.get("track"))
    assert listening.get("track") == voice.get("id") and listening.get("name") == "Voice", ET.tostring(listening)
    step("listen to everything", "select-option", "--name", "Listens to", "--class", "juce::ComboBox", "--exact", "--text", "All the music")
    command("wait-for-locator", "--name", "Bass steps 1", "--exact", "--timeout-ms", 5000)
    assert not any(m.get("track") for m in saved().iter("modulator"))
    # Whatever makes a modulator opens Modulators at it: here a search. An
    # undo or a redo of it leaves the tab that is open.
    step("timeline for the search", "click", "--name", "Timeline", "--class", "osci::TabBar::Tab", "--exact")
    step("select leader to spin", "click", "--class", "MotionTimelineView", "--position", "314,64")
    step("sources tab", "click", "--name", "Sources", "--class", "osci::TabBar::Tab", "--exact")
    step("search spin", "fill", "--class", "motion::ui::SearchField::Field", "--exact", "Spin in 3D")
    time.sleep(1)
    step("spin it", "press", "return", "--class", "motion::ui::SearchField::Field", "--exact")
    wait_undo("Spin in 3D")
    command("wait-for-locator", "--name", "Add modulator", "--exact", "--timeout-ms", 5000)
    step("opened screenshot", "screenshot", "--file", session.artifact_dir / "opened.png", "--scale", "2")
    selected = first(json.loads(command("snapshot", "--json", "--full")), lambda node: node.get("componentName") == "Modulator name")
    assert "Spin" in json.dumps(selected), selected
    step("sources tab again", "click", "--name", "Sources", "--class", "osci::TabBar::Tab", "--exact")
    step("undo the spin", "click", "--name", "Undo", "--class", "osci::WithPopupMenu<motion::icons::Button>", "--exact")
    step("redo the spin", "click", "--name", "Redo", "--class", "osci::WithPopupMenu<motion::icons::Button>", "--exact")
    wait_undo("Spin in 3D")
    time.sleep(.5)
    assert any("Spin" in m.get("name") for m in saved().iter("modulator"))
    command("wait-for-locator", "--name", "Add source", "--exact", "--timeout-ms", 5000)
    step("stayed screenshot", "screenshot", "--file", session.artifact_dir / "stayed.png")
    print("Shared modulators, routing, links and spatial path passed.", flush=True)
finally:
    session.stop_app()
