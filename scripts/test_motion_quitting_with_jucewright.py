#!/usr/bin/env python3
"""Quit while a save still waits for a script to bake, and with a script that can't be baked: nothing is lost without saying so."""
import struct
import sys
import time
import xml.etree.ElementTree as ET
from jucewright_osci_browser.driver import Driver

app = Driver.start("motion-quitting")
session, command, step, find, expect = app.session, app.command, app.step, app.find_all, app.expect

# Slow enough that quitting catches it still baking.
SLOW = "local n = 0; for i = 1, 4000 do n = n + math.sin(i) end; return {0.7*math.cos(phase)+n*0, RADIUS*math.sin(phase)}"
BROKEN = 'error("Not finished yet")'
source = session.artifact_dir / "Orbit.lua"
source.write_text(SLOW.replace("RADIUS", "0.7"))
project = session.artifact_dir / "quitting.osci-motion"
root = ET.Element("motion-project", schema="1")
ET.SubElement(root, "composition", name="Quitting", duration="20", bpm="120", fps="30")
xml = ET.tostring(root, encoding="utf-8")
project.write_bytes(struct.pack("<II", 0x21324356, len(xml)) + xml + b"\0")


def saved():
    data = project.read_bytes()
    return ET.tostring(ET.fromstring(data[8:8 + struct.unpack("<I", data[4:8])[0]])).decode()


def edit(code):
    step("choose the script", "click", "--name", "Orbit.lua", "--role", "listItem", "--exact", "--position", "6,12")
    session.hover_selected_source()
    step("open it", "click", "--name", "Edit Lua...", "--exact")
    step("change it", "fill", "--name", "Lua Code Editor", "--role", "editableText", "--exact", code)


def says(words):
    return any(words in str(node.get("value") or node.get("name")) for node in find(lambda node: "Status message" in (node.get("componentName"), node.get("name"))))


with app:
    if sys.platform != "darwin":
        print("Motion quitting smoke skipped: it quits as macOS does")
        sys.exit(0)
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    step("import Lua", "drop-files", "--file", source, "--class", "MotionEditor", "--exact")
    command("wait-for-locator", "--name", "Bake duration", "--exact")
    step("bake it", "click", "--name", "Bake source", "--class", "juce::TextButton", "--exact")
    session.wait_for_undo("Import source", 60)
    step("save it", "press", "command + s", "--class", "MotionEditor")
    before = saved()

    # Saved and quit at once: it bakes, saves, then quits.
    edit(SLOW.replace("RADIUS", "0.31"))
    step("save the edit", "press", "command + s", "--class", "MotionEditor")
    app.ask_to_quit()
    app.ask_to_quit()
    expect("It quits once the edit is saved", lambda: not app.running(), 60)
    after = saved()
    if after == before:
        raise RuntimeError("The edit wasn't saved before it quit")

    # One that can't be baked is said so first, and goes only when asked again.
    app.launch("motion-quitting-again")
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    command("wait-for-value", "--component-name", "Composition name", "--hidden", "--value", "Quitting", "--timeout-ms", 60000)
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    edit(BROKEN)
    app.ask_to_quit()
    expect("It says the script can't be used", lambda: says("Quit again to leave without it"), 30)
    time.sleep(1)
    if not app.running() or not find(componentName="Lua Code Editor"):
        raise RuntimeError("The script should still be there to put right")
    app.ask_to_quit()
    expect("Asked again, it quits", lambda: not app.running(), 30)
    if saved() != after:
        raise RuntimeError("Quitting shouldn't change the file")
    print("Motion quitting smoke passed")
