#!/usr/bin/env python3
"""Add a webcam and use it: on once added, drawn as a sketch, turned off and on,
another camera chosen (one the system is blocking), recorded, and off when the
project opens again. The cameras are made up, so nobody is asked anything."""
import json
import math
import subprocess
import time
from pathlib import Path
from PIL import Image, ImageDraw
from jucewright_osci_browser.cli import parse_args
from jucewright_osci_browser.session import BrowserSession

session = BrowserSession(parse_args())
if session.build_app_requested:
    session.build_app()
if not session.find_jucewright():
    session.build_jucewright()

# Someone at a desk, in front of a wall.
seen = session.artifact_dir / "seen.png"
seen.parent.mkdir(parents=True, exist_ok=True)
picture = Image.new("RGB", (1280, 720), (196, 192, 184))
draw = ImageDraw.Draw(picture)
for x in range(1280):
    draw.line([(x, 0), (x, 720)], fill=tuple(int(c * (.82 + .25 * x / 1280)) for c in (196, 192, 184)))
draw.ellipse((380, 560, 900, 1100), fill=(70, 90, 130))
draw.rectangle((585, 480, 695, 620), fill=(196, 148, 122))
draw.ellipse((500, 130, 780, 540), fill=(214, 168, 140))
draw.pieslice((490, 100, 790, 420), 180, 360, fill=(58, 42, 34))
for x in (585, 695):
    draw.ellipse((x - 30, 290, x + 30, 322), fill=(245, 243, 238), outline=(60, 40, 32), width=5)
    draw.ellipse((x - 11, 295, x + 11, 317), fill=(40, 30, 26))
    draw.arc((x - 42, 240, x + 42, 300), 200, 340, fill=(58, 42, 34), width=9)
draw.line([(645, 310), (632, 392), (656, 396)], fill=(150, 104, 84), width=7)
draw.arc((590, 400, 692, 470), 15, 165, fill=(130, 58, 56), width=9)
picture.save(seen)

keep = session.keep_app
session.keep_app = False
session.launch_app("motion-webcam", env={"OSCI_MOTION_AUTOMATION_CAMERA": str(seen)})
session.keep_app = keep


def command(*args, check=True):
    result = subprocess.run(session.cli(*[str(arg) for arg in args]), capture_output=True, text=True)
    if check and result.returncode != 0:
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


def find(**wanted):
    tree = json.loads(command("snapshot", "--json", "--full"))
    return [node for node in nodes(tree) if all(node.get(key) == value for key, value in wanted.items())]


def shown(name):
    return any(node.get("visible") for node in find(componentName=name))


def expect(what, test, seconds=8):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if test():
            return
        time.sleep(.2)
    raise RuntimeError(what)


def line():
    """What the webcam's line in Properties says."""
    found = [node for node in find(componentName="Live picture") if node.get("visible")]
    return (found[0].get("title") or found[0].get("name") or "") if found else ""


def save(name):
    path = session.artifact_dir / f"{name}.png"
    command("screenshot", "--file", path)
    return Image.open(path).convert("RGB")


def lit(image):
    """How much of the Preview is drawn on."""
    preview = image.crop((690, 80, 1120, 570)).convert("L")
    return sum(1 for value in preview.getdata() if value > 90)


try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    step("open source menu", "click", "--name", "Add source", "--exact")
    step("open webcams", "click", "--name", "Webcam", "--role", "menuItem", "--exact")
    time.sleep(.4)
    save("menu")
    step("add the desk camera", "click", "--name", "Desk Camera", "--role", "menuItem", "--exact")
    expect("The webcam's line should name its camera", lambda: line().startswith("Desk Camera") and shown("Record capture"))
    expect("Webcam on should show at the foot of the window", lambda: shown("Webcam on"))
    time.sleep(1.2)
    live = save("live")
    if lit(live) < 1500:
        raise RuntimeError("The webcam's picture isn't drawn")
    if any(shown(name) for name in ("Clip source offset", "Clip speed", "Image threshold", "Image points per frame")):
        raise RuntimeError("A webcam has nothing to slip, speed up or cut off")
    step("turn it off", "click", "--component-name", "Turn webcam on or off")
    expect("Webcam on should go", lambda: not shown("Webcam on") and not shown("Record capture"))
    time.sleep(.8)
    off = save("off")
    if lit(off) > 100:
        raise RuntimeError("A webcam that's off still draws")
    step("turn it on", "click", "--component-name", "Turn webcam on or off")
    expect("Back on", lambda: shown("Webcam on") and shown("Record capture"))
    step("record", "click", "--name", "Record capture", "--exact")
    time.sleep(1.6)
    if not line().startswith("Recording"):
        raise RuntimeError(f"It should say it's recording, not {line()!r}")
    save("recording")
    step("discard", "click", "--name", "Discard capture", "--exact")
    # Kept, it is a video like any other, drawn in the webcam's place.
    step("record again", "click", "--name", "Record capture", "--exact")
    time.sleep(3)
    step("stop and keep", "click", "--name", "Stop and keep", "--exact")
    session.wait_for_undo("Capture live source", 60)
    step("use it", "click", "--name", "Use in its clips", "--exact")
    session.wait_for_undo("Use Webcam recording", 5)
    expect("The camera goes off once nothing draws it", lambda: not shown("Webcam on"))
    # It began part way through the clip, so it is black until then.
    step("back to the start", "click", "--name", "Go to start", "--exact")
    time.sleep(1.5)
    if lit(save("before")) > 100:
        raise RuntimeError("The recording should line up with when it was made")
    step("to four seconds", "click-xy", 467, 635)
    time.sleep(1.5)
    if lit(save("recorded")) < 1500:
        raise RuntimeError("The recording isn't drawn")
    if not shown("Video frame rate"):
        raise RuntimeError("A recording is traced as a video is")
    step("undo using it", "click", "--name", "Undo", "--exact")
    expect("The webcam's clip is back, its camera off", lambda: line().startswith("Desk Camera") and not shown("Webcam on"))
    step("turn it on again", "click", "--component-name", "Turn webcam on or off")
    expect("On once more", lambda: shown("Webcam on"))
    step("choose another camera", "click", "--component-name", "Live picture")
    time.sleep(.4)
    save("choosing")
    step("choose the side camera", "click", "--name", "Side Camera", "--role", "menuItem", "--exact")
    expect("The system blocks the side camera", lambda: "blocking the camera" in line() and not shown("Record capture") and not shown("Webcam on"))
    save("blocked")
    session.wait_for_undo("Choose camera", 5.0)
    step("undo", "click", "--name", "Undo", "--exact")
    expect("Back to the desk camera, still on", lambda: line().startswith("Desk Camera") and shown("Webcam on"))
    print("Motion webcam smoke passed")
except Exception:
    save("failed")
    raise
finally:
    if not keep:
        session.stop_app()
