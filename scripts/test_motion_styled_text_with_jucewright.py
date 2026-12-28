#!/usr/bin/env python3
"""Words of a title, and of a lyric, given a font, size and style of their own, through the UI."""
import sys
import struct
import xml.etree.ElementTree as ET
from jucewright_osci_browser.driver import Driver

# A monospace family installed by default on each platform.
FONT = {"darwin": "Menlo", "win32": "Consolas"}.get(sys.platform, "DejaVu Sans Mono")

app = Driver.start("motion-styled-text")
session, command, step = app.session, app.command, app.step

root = ET.Element("motion-project", schema="1")
ET.SubElement(root, "composition", name="Styled text study", duration="180", bpm="120", fps="30")
xml = ET.tostring(root, encoding="utf-8")
project = session.artifact_dir / "styled-text.osci-motion"
project.write_bytes(struct.pack("<II", 0x21324356, len(xml)) + xml + b"\0")


def field(name):
    return app.find(lambda node: node.get("visible", True), componentName=name)


def saved_asset():
    step("save", "press", "command + s", "--class", "MotionEditor")
    data = project.read_bytes()
    root = ET.fromstring(data[8:8 + struct.unpack("<I", data[4:8])[0]])
    return root.find("./composition/asset")


def styled():
    return [dict(words.attrib) for words in saved_asset().find("typography").findall("words")]


def check(label, actual, wanted):
    if actual != wanted:
        raise RuntimeError(f"{label}: {actual}, expected {wanted}")


# How macOS gets about in text, on keys every system has: more rows than are
# written here, or as many letters as the row has.
ELSEWHERE = {"command + up": ("up", 6), "command + down": ("down", 6), "command + right": ("right", 0), "command + shift + right": ("shift + right", 0)}


def press(label, key, times=1, row=0):
    if sys.platform != "darwin" and key in ELSEWHERE:
        key, times = ELSEWHERE[key]
        times = times or row
    for _ in range(times):
        step(label, "press", key, "--class", "motion::ui::StyledTextBox")


def shot(name):
    step(name, "screenshot", "--file", session.artifact_dir / f"{name}.png", "--scale", "2")


def edit():
    session.hover_selected_source()
    step("open the words", "click", "--name", "Edit text...", "--exact")
    command("wait-for-locator", "--name", "Source text", "--class", "motion::ui::StyledTextBox", "--exact")


def apply(undo="Edit text source"):
    step("apply", "click", "--name", "Apply text", "--exact")
    session.wait_for_undo(undo)


with app:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    session.open_project(project)
    step("size workspace", "resize-window", "--w", "1440", "--h", "900")
    source = session.artifact_dir / "Title.txt"
    source.write_text("Paper boats\nat midnight")
    step("import text", "drop-files", "--file", source, "--class", "MotionEditor", "--exact")
    command("wait-for-locator", "--name", "Title.txt", "--class", "juce::Label", "--exact")
    edit()
    step("centred", "click", "--name", "Align centre", "--exact")
    # Nothing chosen: there is nothing for a size to be beside.
    check("Size with nothing chosen", field("Text size").get("enabled"), False)
    shot("nothing-chosen")
    # The last word, by its keys, bigger.
    press("to the end", "command + down")
    press("choose the last word", "option + shift + left")
    shot("a-plain-word")
    check("chosen", field("Text status").get("value") or field("Text status").get("text"), "8 of 23 characters")
    step("bigger", "set-value", "--component-name", "Text size", "--exact", "160")
    shot("a-bigger-word")
    # "boats", bold, italic and in another font.
    press("up", "command + up")
    press("to the end of the row", "command + right", row=len("Paper boats"))
    press("choose boats", "option + shift + left")
    press("bold", "command + B")
    press("italic", "command + I")
    step("its font", "select-option", "--name", "Text font family", "--class", "juce::ComboBox", "--exact", "--text", FONT)
    shot("two-styles")
    press("everything", "command + A")
    shot("mixed")
    check("sizes differ", field("Text size").get("value"), "Mixed")
    # Typed into a styled word, it goes on in its style.
    press("to the end", "command + down")
    step("type on", "type", "--name", "Source text", "--class", "motion::ui::StyledTextBox", "--exact", "s")
    apply()
    check("saved", styled(), [{"start": "6", "length": "5", "family": FONT, "style": "3"}, {"start": "15", "length": "9", "size": "1.6000000000000001"}])
    shot("applied")

    # Cleared, and undone in the editor.
    edit()
    press("to the end", "command + down")
    press("choose it", "option + shift + left")
    step("clear", "click", "--name", "Clear style", "--exact")
    check("cleared", field("Text size").get("value"), "100")
    press("undo", "command + Z")
    check("undone", field("Text size").get("value"), "160")
    press("clear by its key", "command + \\")
    apply()
    check("one left", [each["start"] for each in styled()], ["6"])

    # A lyric: the words are styled, never its times, and the marks don't show.
    song = session.artifact_dir / "Paper boats.lrc"
    song.write_text("[00:01.00]Fold the paper\n[00:03.00]Set it down\n[00:05.00]\n")
    step("import the words", "drop-files", "--file", song, "--class", "MotionEditor", "--exact")
    command("wait-for-locator", "--name", "Paper boats.lrc", "--class", "juce::Label", "--exact")
    session.hover_selected_source()
    step("open the lyrics", "click", "--name", "Edit lyrics...", "--exact")
    command("wait-for-locator", "--name", "Source text", "--class", "motion::ui::StyledTextBox", "--exact")
    press("first row", "command + up")
    press("its whole row", "command + shift + right", row=len("[0:01.000 - 0:03.000] Fold the paper"))
    step("bigger", "set-value", "--component-name", "Text size", "--exact", "200")
    shot("a-bigger-lyric")
    step("wrap", "set-value", "--component-name", "Text wrap", "--exact", "10")
    shot("wrapped")
    apply("Edit lyrics")
    shot("lyrics-applied")
    kinds = [asset.find("typography").get("wrap") for asset in ET.fromstring((lambda data: data[8:8 + struct.unpack("<I", data[4:8])[0]])((saved_asset(), project.read_bytes())[1])).findall("./composition/asset") if asset.find("typography") is not None]
    check("wraps", kinds, [None, "10"])
    session.hover_selected_source()
    step("open them again", "click", "--name", "Edit lyrics...", "--exact")
    command("wait-for-locator", "--name", "Source text", "--class", "motion::ui::StyledTextBox", "--exact")
    shown = field("Source text").get("value") or ""
    if "font" in shown or "Fold the paper" not in shown:
        raise RuntimeError(f"The lyrics read {shown!r}")
    press("first row", "command + up")
    press("to its end", "command + right", row=len("[0:01.000 - 0:03.000] Fold the paper"))
    press("its last word", "option + shift + left")
    check("still bigger", field("Text size").get("value"), "200")
    print("Words styled by size, font, bold and italic, mixed, cleared and undone, in a title and in lyrics, passed.", flush=True)
