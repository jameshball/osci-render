#!/usr/bin/env python3
"""Particles: added from Add source, each way they can come out, what they are drawn as, one coming out of another, and off a drawing's lines."""
import subprocess
import time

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
session.launch_app("motion-particles")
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


def lit(image):
    return sum(1 for value in image.crop((1380, 160, 2240, 1140)).convert("L").getdata() if value > 90)


def add():
    step("open Add source", "click", "--name", "Add source", "--exact")
    step("add particles", "click", "--name", "Particles", "--role", "menuItem", "--exact")
    session.wait_for_undo("Add particles", 10)


def choose(way):
    step(way, "click", "--name", "Particles: " + way, "--exact")
    session.wait_for_undo("Change how particles come out", 5)
    time.sleep(1.2)


try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    add()
    step("half a second in", "click-xy", 187 + 35, 635)
    time.sleep(1.5)
    if lit(save("burst")) < 300:
        raise RuntimeError("A new burst should show")
    for way in ("Jet", "Fall", "Drift"):
        choose(way)
        if lit(save(way.lower())) < 100:
            raise RuntimeError(way + " should show")
    choose("Burst")
    # In the Scene: the circle pulled out to throw them further, and the end of
    # the dashed path pulled down to make them heavier.
    step("throw further", "drag-xy", 441, 191, 441, 150, "--steps", 8)
    session.wait_for_undo("Change Far", 5)
    save("further")
    step("make them heavier", "click", "--name", "Undo", "--exact")
    step("more", "click", "--name", "Advanced settings", "--exact")
    time.sleep(.6)
    save("more")
    step("a floor", "set-value", "--component-name", "particles.floor", "--exact", "-0.6")
    session.wait_for_undo("Change Floor", 5)
    command("wait-for-locator", "--component-name", "particles.bounce", "--exact")
    add()
    step("come out of", "select-option", "--name", "Come out of", "--class", "juce::ComboBox", "--exact", "--text", "Particles")
    session.wait_for_undo("Change what particles come out of", 5)
    step("as ripples", "select-option", "--name", "Drawn as", "--class", "juce::ComboBox", "--exact", "--text", "Ripple")
    session.wait_for_undo("Change what particles are drawn as", 5)
    step("as they land", "click-xy", 187 + 125, 635)
    time.sleep(1.5)
    save("ripples")
    # Off the lines of a drawing, and drawn as it.
    step("import the cat", "drop-files", "--file", session.root_dir / "Resources/svg/cat.svg", "--class", "MotionEditor", "--exact")
    time.sleep(1.5)
    add()
    step("off the cat", "select-option", "--name", "Come out of", "--class", "juce::ComboBox", "--exact", "--text", "cat.svg")
    session.wait_for_undo("Change what particles come out of", 5)
    step("a moment in", "click-xy", 187 + 150, 635)
    time.sleep(1)
    save("off-lines")
    step("as cats", "select-option", "--name", "Drawn as", "--class", "juce::ComboBox", "--exact", "--text", "cat.svg")
    session.wait_for_undo("Change what particles are drawn as", 5)
    time.sleep(1)
    save("as-cats")
    step("as dots again", "select-option", "--name", "Drawn as", "--class", "juce::ComboBox", "--exact", "--text", "Dot")
    session.wait_for_undo("Change what particles are drawn as", 5)
    print("Motion particles smoke passed")
except Exception:
    save("failed")
    raise
finally:
    if not keep:
        session.stop_app()
