#!/usr/bin/env python3
"""Particles: added from Add source, each way they can come out, what they are drawn as, one coming out of another, and off a drawing's lines."""
import math
import time
from jucewright_osci_browser.driver import Driver, lit, write_tone

app = Driver.start("motion-particles")
session, command, step = app.session, app.command, app.step
# The Preview, in a picture twice the size.
PREVIEW = (1380, 160, 2240, 1140)


def save(name):
    return app.save(name, scale=2)


def chosen(name):
    node = app.find(lambda each: each.get("visible", True), name=name)
    if node is None:
        raise RuntimeError(name + " isn't shown")
    if not node.get("checked"):
        raise RuntimeError(name + " should be chosen")


def add():
    # A modulator made just before opened its own tab.
    step("sources", "click", "--name", "Sources", "--class", "osci::TabBar::Tab", "--exact")
    step("open Add source", "click", "--name", "Add source", "--exact")
    step("add particles", "click", "--name", "Particles", "--role", "menuItem", "--exact")
    session.wait_for_undo("Add particles", 10)


def choose(way):
    step(way, "click", "--name", "Particles: " + way, "--exact")
    session.wait_for_undo("Change how particles come out", 5)
    time.sleep(1.2)


with app:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    add()
    step("half a second in", "click-xy", 187 + 35, 635)
    time.sleep(1.5)
    if lit(save("burst"), PREVIEW) < 300:
        raise RuntimeError("A new burst should show")
    for way in ("Jet", "Fall", "Drift"):
        choose(way)
        if lit(save(way.lower()), PREVIEW) < 100:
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
    # A burst goes off with the music at a click, and says which it follows.
    for name in ("Drums", "Voice"):
        write_tone(session.artifact_dir / f"{name}.wav", lambda i: 20000 * math.exp(-(i % 12000) / 900) * math.sin(i % 12000 / 12), 4)
    add()
    time.sleep(1)
    save("once")
    chosen("Bursts: Once")
    step("a song", "drop-files", "--file", session.artifact_dir / "Drums.wav", "--class", "MotionEditor", "--exact")
    session.wait_for_undo("Import audio", 20)
    add()
    step("with the music", "click", "--name", "Bursts: With the music", "--exact")
    session.wait_for_undo("Burst with the music", 5)
    chosen("Bursts: With the music")
    time.sleep(1)
    save("with-music")
    step("another", "drop-files", "--file", session.artifact_dir / "Voice.wav", "--class", "MotionEditor", "--exact")
    session.wait_for_undo("Import audio", 20)
    add()
    step("which music", "click", "--name", "Bursts: With the music", "--exact")
    time.sleep(.5)
    step("which screenshot", "screenshot", "--source", "native", "--file", session.artifact_dir / "which.png")
    step("the drums", "click", "--name", "Drums.wav", "--role", "menuItem", "--exact")
    session.wait_for_undo("Burst with the music", 5)
    chosen("Bursts: With Drums")
    time.sleep(1)
    save("with-drums")
    step("once again", "click", "--name", "Bursts: Once", "--exact")
    session.wait_for_undo("Burst once", 5)
    chosen("Bursts: Once")
    print("Motion particles smoke passed")
