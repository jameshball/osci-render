#!/usr/bin/env python3
"""Add a webcam and use it: on once added, drawn as a sketch, turned off and on,
another camera chosen (one the system is blocking), recorded, and asked about
when the app quits while it records. The cameras are made up, so nobody is asked anything."""
import sys
import time
from PIL import Image, ImageDraw
from jucewright_osci_browser.driver import Driver, lit

app = Driver()
session, command, step, find, expect, save = app.session, app.command, app.step, app.find_all, app.expect, app.save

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

app.launch("motion-webcam", env={"OSCI_MOTION_AUTOMATION_CAMERA": str(seen)})


def shown(name):
    return any(node.get("visible") for node in find(componentName=name))


def line():
    """What the webcam's line in Properties says."""
    found = [node for node in find(componentName="Live picture") if node.get("visible")]
    return (found[0].get("title") or found[0].get("name") or "") if found else ""


with app:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    step("open source menu", "click", "--name", "Add source", "--exact")
    step("open webcams", "click", "--name", "Webcam", "--role", "menuItem", "--exact")
    time.sleep(.4)
    save("menu")
    step("add the desk camera", "click", "--name", "Desk Camera", "--role", "menuItem", "--exact")
    expect("The webcam's line should name its camera", lambda: line().startswith("Desk Camera") and shown("Record live source"))
    expect("Webcam on should show at the foot of the window", lambda: shown("Inputs on"))
    time.sleep(1.2)
    live = save("live")
    if lit(live) < 1500:
        raise RuntimeError("The webcam's picture isn't drawn")
    if any(shown(name) for name in ("Clip source offset", "Clip speed", "Image threshold", "Image points per frame")):
        raise RuntimeError("A webcam has nothing to slip, speed up or cut off")
    step("turn it off", "click", "--component-name", "Turn live source on or off")
    expect("Webcam on should go", lambda: not shown("Inputs on") and not shown("Record live source"))
    time.sleep(.8)
    off = save("off")
    if lit(off) > 100:
        raise RuntimeError("A webcam that's off still draws")
    step("turn it on", "click", "--component-name", "Turn live source on or off")
    expect("Back on", lambda: shown("Inputs on") and shown("Record live source"))
    step("record", "click", "--name", "Record live source", "--exact")
    time.sleep(1.6)
    if not line().startswith("Recording"):
        raise RuntimeError(f"It should say it's recording, not {line()!r}")
    save("recording")
    step("discard", "click", "--name", "Discard recording", "--exact")
    # Kept, it is a video like any other, drawn in the webcam's place.
    step("record again", "click", "--name", "Record live source", "--exact")
    time.sleep(3)
    step("stop and keep", "click", "--name", "Stop and keep", "--exact")
    session.wait_for_undo("Add Webcam recording", 60)
    step("use it", "click", "--name", "Use in its clips", "--exact")
    session.wait_for_undo("Use Webcam recording", 5)
    expect("The camera goes off once nothing draws it", lambda: not shown("Inputs on"))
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
    expect("The webcam's clip is back, its camera off", lambda: line().startswith("Desk Camera") and not shown("Inputs on"))
    step("turn it on again", "click", "--component-name", "Turn live source on or off")
    expect("On once more", lambda: shown("Inputs on"))
    step("choose another camera", "click", "--component-name", "Live picture")
    time.sleep(.4)
    save("choosing")
    step("choose the side camera", "click", "--name", "Side Camera", "--role", "menuItem", "--exact")
    expect("The system blocks the side camera", lambda: ("permission to use the camera" in line() if sys.platform == "linux" else "blocking the camera" in line() and not shown("Inputs on")) and not shown("Record live source"))
    save("blocked")
    session.wait_for_undo("Choose camera", 5.0)
    step("undo", "click", "--name", "Undo", "--exact")
    expect("Back to the desk camera, still on", lambda: line().startswith("Desk Camera") and shown("Inputs on"))
    # Quitting while it records asks first, once however often it's asked.
    if sys.platform == "darwin":
        question = "You're still recording Webcam"
        asked = lambda: [node for node in find(text=question) + find(name=question) if node.get("visible")]
        step("record to quit", "click", "--name", "Record live source", "--exact")
        time.sleep(1.5)
        app.ask_to_quit()
        expect("It should ask before it quits", asked)
        save("quitting")
        step("stay", "click", "--name", "Cancel", "--exact")
        expect("Cancel goes back to it, still recording", lambda: not asked() and line().startswith("Recording"))
        app.ask_to_quit()
        expect("It should ask again", asked)
        app.ask_to_quit()
        time.sleep(1)
        if len(find(name="Keep it")) != 1:
            raise RuntimeError("One question at a time")
        step("keep it", "click", "--name", "Keep it", "--exact")
        expect("It quits once the recording is in the project", lambda: not app.running(), 60)
        app.launch("motion-webcam-again", env={"OSCI_MOTION_AUTOMATION_CAMERA": str(seen)})
        app.ask_to_quit()
        expect("With nothing recording it quits at once", lambda: not app.running())
    print("Motion webcam smoke passed")
