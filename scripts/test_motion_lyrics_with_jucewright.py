#!/usr/bin/env python3
"""Drop a lyric file on a project with a song in it: it starts with the song,
shows its lines, and its words are edited in the text editor."""
import json
import math
import struct
import subprocess
import time
import wave
from pathlib import Path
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
session.launch_app("motion-lyrics")
session.keep_app = keep


def command(*args):
    result = subprocess.run(session.cli(*[str(arg) for arg in args]), capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"{args}: {result.stdout}{result.stderr}")
    return result.stdout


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


def said(text, seconds=15):
    """Waits until something on screen says `text`."""
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        for node in nodes(json.loads(command("snapshot", "--json", "--full"))):
            if any(text in str(node.get(key) or "") for key in ("name", "value", "text", "title")):
                return
        time.sleep(.2)
    raise RuntimeError(f"Nothing says {text!r}")


def save(name):
    path = session.artifact_dir / f"{name}.png"
    command("screenshot", "--file", path)
    return Image.open(path).convert("RGB")


def lit(image):
    preview = image.crop((690, 80, 1120, 570)).convert("L")
    return sum(1 for value in preview.getdata() if value > 90)


song = session.artifact_dir / "paper-boats.wav"
with wave.open(str(song), "wb") as out:
    out.setnchannels(1)
    out.setsampwidth(2)
    out.setframerate(22050)
    out.writeframes(b"".join(struct.pack("<h", int(6000 * math.sin(i * .06))) for i in range(22050 * 12)))
words = session.artifact_dir / "Paper boats.lrc"
words.write_text("[ti:Paper boats]\n[00:02.00]Fold the paper, fold it twice\n[00:05.00]Set it down on city rain\n[00:08.00]\n[00:09.00]Carry me\nno time on this one\n", encoding="utf-8")
empty = session.artifact_dir / "Nothing.srt"
empty.write_text("just words\n", encoding="utf-8")

try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    step("import the song", "drop-files", "--file", song, "--class", "MotionEditor", "--exact")
    session.wait_for_undo("Import audio", 20)
    step("import the words", "drop-files", "--file", words, "--class", "MotionEditor", "--exact")
    session.wait_for_undo("Import source", 20)
    said("Paper boats.lrc added: 3 lines, starting with paper-boats.wav. 1 more had no time it could read.")
    time.sleep(1)
    if lit(save("before-the-first")) > 100:
        raise RuntimeError("Nothing should show before the first line")
    # The ruler, 70 px a second from the names' edge at 187.
    step("to the first line", "click-xy", 187 + 3 * 70, 635)
    time.sleep(1.2)
    if lit(save("first-line")) < 400:
        raise RuntimeError("The first line should show at three seconds")
    session.hover_selected_source()
    step("open the words", "click", "--name", "Edit lyrics...", "--exact")
    command("wait-for-locator", "--name", "Source text", "--class", "motion::ui::StyledTextBox", "--exact")
    save("editor")
    step("change them", "fill", "--name", "Source text", "--class", "motion::ui::StyledTextBox", "--exact", "[0:02.0 - 0:06.0] Fold it once\n[0:09.0 - 0:12.0] Carry me")
    step("apply", "click", "--name", "Apply text", "--exact")
    session.wait_for_undo("Edit lyrics", 10)
    time.sleep(1)
    before = lit(save("first-again"))
    # Fewer, shorter lines, so they are set larger.
    if before < lit(Image.open(session.artifact_dir / "first-line.png").convert("RGB")) * .8:
        raise RuntimeError("The changed words should show")
    step("undo", "click", "--name", "Undo", "--exact")
    session.wait_for_undo("Import source", 5)
    # Its lines in a lane of their own: one dragged, one trimmed, one deleted.
    row, lane = 720, 747
    x_of = lambda seconds: round(187 + seconds * 70)
    step("choose the clip", "click-xy", x_of(8.5), row)
    save("words-in-clip")
    step("show its lines", "press", "u", "--class", "MotionTimelineView")
    time.sleep(.5)
    step("over a line", "mouse-move", x_of(6.5), lane)
    save("lane")
    step("press the second", "mouse-down", x_of(6.5), lane)
    step("move it", "mouse-move", x_of(6.7), lane)
    step("move it more", "mouse-move", x_of(7), lane)
    save("dragging")
    step("let go", "mouse-up", x_of(7), lane)
    session.wait_for_undo("Move line", 5)
    step("trim its start", "drag-xy", x_of(5.5) + 2, lane, x_of(6.5) + 2, lane, "--steps", 8)
    session.wait_for_undo("Trim line", 5)
    save("trimmed")
    view = next(node["bounds"] for node in nodes(json.loads(command("snapshot", "--json", "--full"))) if node.get("class") == "MotionTimelineView")
    step("open it at its words", "click", "--class", "MotionTimelineView", "--position", f"{x_of(7.5) - view['x']},{lane - view['y']}", "--click-count", "2")
    command("wait-for-locator", "--name", "Source text", "--class", "motion::ui::StyledTextBox", "--exact")
    said("[0:06.500 - 0:08.500] Set it down on city rain")
    save("at-its-line")
    step("leave it", "click", "--name", "Cancel", "--exact")
    step("choose the first", "click-xy", x_of(3.5), lane)
    step("delete it", "press", "delete", "--class", "MotionTimelineView")
    session.wait_for_undo("Delete line", 5)
    save("deleted")
    step("import one with nothing in it", "drop-files", "--file", empty, "--class", "MotionEditor", "--exact")
    said("No lines with times in this .srt file.")
    print("Motion lyrics smoke passed")
except Exception:
    save("failed")
    raise
finally:
    if not keep:
        session.stop_app()
