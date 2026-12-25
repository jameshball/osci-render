#!/usr/bin/env python3
"""Bars and Landscape: added from Add source under Music, flat with no song, standing up with one, and bent into a ring."""
import subprocess
import math
import struct
import time
import wave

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
session.launch_app("motion-music-shapes")
session.keep_app = keep


def command(*args):
    result = subprocess.run(session.cli(*args), capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"{args}: {result.stdout}{result.stderr}")
    return result.stdout


def step(label, *args):
    if not session.run_step(label, session.cli(*args)):
        raise RuntimeError(label)


def save(name):
    path = session.artifact_dir / f"{name}.png"
    command("screenshot", "--file", path, "--scale", "2")
    return Image.open(path).convert("RGB")


def tallest(image):
    """How far up the Preview anything reaches, in pixels from its top."""
    preview = image.crop((1380, 160, 2240, 1140)).convert("L").point(lambda value: 255 if value > 90 else 0)
    return preview.getbbox()[1]


# A second of a low note, then one with a high note too, over and over.
song = session.artifact_dir / "song.wav"
with wave.open(str(song), "wb") as out:
    out.setnchannels(1)
    out.setsampwidth(2)
    out.setframerate(24000)
    out.writeframes(b"".join(struct.pack("<h", int(9000 * (math.sin(i * 2 * math.pi * 90 / 24000) * (i % 12000 < 6000) + math.sin(i * 2 * math.pi * 3000 / 24000) * (i % 24000 > 12000)))) for i in range(24000 * 8)))


def add(name):
    step("add source", "click", "--name", "Add source", "--exact")
    step("music", "click", "--name", "Music", "--role", "menuItem", "--exact")
    step(name, "click", "--name", name, "--role", "menuItem", "--exact")
    session.wait_for_undo("Add " + name.lower(), 10)


try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    add("Bars")
    command("wait-for-locator", "--component-name", "generator.bars", "--exact")
    time.sleep(2)
    flat = tallest(save("flat"))
    step("a song", "drop-files", "--file", song, "--class", "MotionEditor", "--exact")
    session.wait_for_undo("Import audio", 20)
    step("into it", "click-xy", 187 + round(1.7 * 70), 635)
    time.sleep(4)
    standing = tallest(save("standing"))
    print(flat, standing)
    if not standing < flat - 150:
        raise RuntimeError("Bars should stand up with a song")
    step("the bars again", "click-xy", 187 + 40, 688)
    step("bend", "set-value", "--component-name", "generator.bend", "--exact", "360")
    session.wait_for_undo("Change Bend")
    time.sleep(2)
    save("ring")
    step("undo", "click", "--name", "Undo", "--exact")
    add("Landscape")
    command("wait-for-locator", "--component-name", "generator.lines", "--exact")
    time.sleep(3)
    save("landscape")
    print("Motion music shapes smoke passed")
except Exception:
    save("failed")
    raise
finally:
    if not keep:
        session.stop_app()
