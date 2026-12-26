#!/usr/bin/env python3
"""Bars and Landscape: added from Add source under Music, flat with no song, standing up with one, and bent into a ring."""
import math
import time
from jucewright_osci_browser.driver import Driver, write_tone

app = Driver.start("motion-music-shapes")
session, command, step = app.session, app.command, app.step


def save(name):
    return app.save(name, scale=2)


def tallest(image):
    """How far up the Preview anything reaches, in pixels from its top."""
    preview = image.crop((1380, 160, 2240, 1140)).convert("L").point(lambda value: 255 if value > 90 else 0)
    return preview.getbbox()[1]


# A second of a low note, then one with a high note too, over and over.
song = session.artifact_dir / "song.wav"
write_tone(song, lambda i: 9000 * (math.sin(i * 2 * math.pi * 90 / 24000) * (i % 12000 < 6000) + math.sin(i * 2 * math.pi * 3000 / 24000) * (i % 24000 > 12000)), 8)


def add(name):
    step("add source", "click", "--name", "Add source", "--exact")
    step("music", "click", "--name", "Music", "--role", "menuItem", "--exact")
    step(name, "click", "--name", name, "--role", "menuItem", "--exact")
    session.wait_for_undo("Add " + name.lower(), 10)


with app:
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
