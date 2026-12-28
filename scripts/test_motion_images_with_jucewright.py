#!/usr/bin/env python3
"""Exercise raster preparation, GIF import and undoable source settings."""
import json
import subprocess
from PIL import Image, ImageDraw
from jucewright_osci_browser.cli import parse_args
from jucewright_osci_browser.session import BrowserSession

session = BrowserSession(parse_args())
if session.build_app_requested:
    session.build_app()
if not session.find_jucewright():
    session.build_jucewright()
keep = session.keep_app
session.keep_app = False
session.launch_app("motion-images")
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


def wait_undo(label):
    session.wait_for_undo(label, 10.0)


def combo_value(name):
    tree = json.loads(command("snapshot", "--json", "--full"))
    return next(node["value"] for node in nodes(tree) if node.get("componentName") == name and "value" in node)


def visible(name):
    tree = json.loads(command("snapshot", "--json", "--full"))
    return any(node.get("componentName") == name and node.get("visible") for node in nodes(tree))


png = session.artifact_dir / "Signal.png"
image = Image.new("RGBA", (192, 128), (0, 0, 0, 0))
draw = ImageDraw.Draw(image)
draw.polygon([(18, 100), (18, 28), (64, 64), (64, 100)], fill=(40, 225, 255, 255))
draw.polygon([(74, 100), (74, 64), (120, 28), (120, 100)], fill=(255, 70, 190, 255))
draw.rectangle((140, 28, 174, 100), fill=(255, 195, 50, 255))
image.save(png)
gif = session.artifact_dir / "Pulse.gif"
frames = []
for radius, colour in [(18, (255, 60, 40)), (27, (40, 255, 90)), (36, (40, 100, 255))]:
    frame = Image.new("RGBA", (96, 96), (0, 0, 0, 0))
    ImageDraw.Draw(frame).ellipse((48-radius, 48-radius, 48+radius, 48+radius), outline=colour + (255,), width=4)
    frames.append(frame)
frames[0].save(gif, save_all=True, append_images=frames[1:], duration=[100, 300, 200], loop=0, disposal=2, transparency=0)

try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    # Added as it comes, traced as outlines; how it's traced is in Properties.
    step("import PNG", "drop-files", "--file", png, "--class", "MotionEditor", "--exact")
    wait_undo("Import source")
    command("wait", "--ms", 500)
    assert combo_value("Image trace mode") == "Outlines"
    step("colored outlines screenshot", "screenshot", "--file", session.artifact_dir / "outlines.png")
    step("choose scanlines", "set-value", "--name", "Image trace mode", "--exact", "Scanlines")
    wait_undo("Trace image as scanlines")
    # Detail left as outlines had it follows the scanlines' own.
    assert combo_value("Image detail") == "64 px"
    step("choose explicit image detail", "select-option", "--name", "Image detail", "--class", "juce::ComboBox", "--exact", "--text", "128 px")
    wait_undo("Change image detail")
    # Detail chosen stays as the trace changes.
    command("set-value", "--name", "Image trace mode", "--exact", "Outlines")
    wait_undo("Trace image as outlines")
    command("set-value", "--name", "Image trace mode", "--exact", "Scanlines")
    wait_undo("Trace image as scanlines")
    assert combo_value("Image detail") == "128 px"
    step("restore scanline detail", "select-option", "--name", "Image detail", "--class", "juce::ComboBox", "--exact", "--text", "64 px")
    wait_undo("Change image detail")
    command("wait", "--ms", 500)
    step("scanline screenshot", "screenshot", "--file", session.artifact_dir / "scanlines.png")
    # A Hilbert curve over it, as dense as it is bright.
    step("choose Hilbert", "set-value", "--name", "Image trace mode", "--exact", "Hilbert")
    wait_undo("Trace image as a Hilbert curve")
    # A scope with brightness, so by colour unless told otherwise.
    assert combo_value("Image shading") == "Brightness", combo_value("Image shading")
    command("wait", "--ms", 500)
    step("Hilbert by colour screenshot", "screenshot", "--file", session.artifact_dir / "hilbert-colour.png")
    step("choose density", "set-value", "--name", "Image shading", "--exact", "Density")
    wait_undo("Shade by density")
    assert combo_value("Image shading") == "Density"
    command("wait", "--ms", 500)
    step("Hilbert by density screenshot", "screenshot", "--file", session.artifact_dir / "hilbert-density.png")
    # A sketch asks only how much to draw, and at what detail.
    step("choose Sketch", "set-value", "--name", "Image trace mode", "--exact", "Sketch")
    wait_undo("Trace image as a sketch")
    assert not visible("Image threshold") and not visible("Image points per frame") and not visible("Invert image")
    assert visible("Sketch lines") and visible("Image detail")
    command("wait", "--ms", 500)
    step("sketch screenshot", "screenshot", "--file", session.artifact_dir / "sketch.png")
    # Each change undoes at once, back to the outlines it was added with.
    for _ in range(8):
        step("undo a change", "click", "--name", "Undo", "--exact")
    wait_undo("Import source")
    assert combo_value("Image trace mode") == "Outlines"
    assert combo_value("Image detail") == "256 px"
    step("import GIF", "drop-files", "--file", gif, "--class", "MotionEditor", "--exact")
    command("wait-for-locator", "--name", "Pulse.gif", "--role", "label", "--exact")
    command("wait", "--ms", 500)
    step("combined image workspace", "screenshot", "--file", session.artifact_dir / "workspace.png")
    step("compact workspace", "resize-window", "--w", 1100, "--h", 700)
    step("compact image workspace screenshot", "screenshot", "--file", session.artifact_dir / "compact.png")
    print("Motion image workflow passed", flush=True)
finally:
    session.stop_app()
