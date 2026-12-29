#!/usr/bin/env python3
"""Add a live sound and use it: on once added, a picture that follows it moving with the timeline stopped, turned off
and on, another input chosen (one the system is blocking), off when its clip goes and when its project is opened
again, which offers to turn it on; recorded; and too much to work out live said so, with the way to Record. The inputs
are made up, so nobody is asked anything."""
import math
import shutil
import sys
import time
from PIL import Image, ImageDraw
from jucewright_osci_browser.driver import Driver, write_tone

app = Driver()
session, command, step, find, expect, save = app.session, app.command, app.step, app.find_all, app.expect, app.save

# A kick drum twice a second.
heard = session.artifact_dir / "heard.wav"
heard.parent.mkdir(parents=True, exist_ok=True)
write_tone(heard, lambda i: 26000 * math.exp(-(i % 12000) / 24000 * 16) * math.sin(2 * math.pi * 55 * (i % 12000) / 24000), 10)
seen = session.artifact_dir / "seen.png"
picture = Image.new("RGB", (640, 360), "black")
ImageDraw.Draw(picture).ellipse((200, 60, 440, 300), fill="white")
picture.save(seen)
ENV = {"OSCI_MOTION_AUTOMATION_SOUND": str(heard), "OSCI_MOTION_AUTOMATION_CAMERA": str(seen)}
app.launch("motion-live-sound", env=ENV)


def shown(name):
    return any(node.get("visible") for node in find(componentName=name))


def line():
    """What the live sound's line in Properties says."""
    found = [node for node in find(componentName="Live picture") if node.get("visible")]
    return (found[0].get("title") or found[0].get("name") or "") if found else ""


def widths(count=14):
    """How wide the Preview's picture is, a few times over."""
    result = []
    for index in range(count):
        box = save("wide").crop((690, 80, 1120, 570)).convert("L").point(lambda value: 255 if value > 90 else 0).getbbox()
        result.append(box[2] - box[0] if box else 0)
        time.sleep(.07)
    return result


with app:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    project = app.make({"name": "Live", "duration": 10, "objects": [{"name": "Square", "generator": "rectangle", "properties": {"scale.x": .4, "scale.y": .4}}],
                        "modulators": [{"name": "Music", "waveform": "soundtrack", "band": "bass", "hits": True, "fall": .3, "routes": [{"to": "Square", "property": "scale.x", "amount": .5}]}]}, "live")
    step("open", "drop-files", "--file", project, "--class", "MotionEditor", "--exact")
    expect("The project should open", lambda: any("Square" in str(node.get("name")) for node in find()))
    time.sleep(2)
    still = widths(4)
    step("open source menu", "click", "--name", "Add source", "--exact")
    expect("The menu should open", lambda: any(node.get("name") == "Live sound" for node in find()))
    step("open live sounds", "click", "--name", "Live sound", "--role", "menuItem", "--exact")
    time.sleep(.4)
    save("menu", 2)
    listed = [node.get("name") for node in find(role="menuItem")]
    if not all(name in listed for name in ("Desk Microphone", "Side Input", "Music Player", "Everything playing")):
        raise RuntimeError(f"Inputs and what other apps play should be listed: {listed}")
    step("add the desk microphone", "click", "--name", "Desk Microphone", "--role", "menuItem", "--exact")
    expect("Its line should name the input", lambda: line().startswith("Desk Microphone") and shown("Live sound level"))
    expect("It should be said at the foot of the window", lambda: shown("Inputs on"))
    time.sleep(1.5)
    save("live", 2)
    moving = widths()
    print("still", still, "live", moving)
    if max(moving) < max(still) * 1.4 or min(moving) > max(still) * 1.2:
        raise RuntimeError("The square should jump with the drums, the timeline stopped")
    if any(shown(name) for name in ("Clip source offset", "Clip speed")):
        raise RuntimeError("A live sound has nothing to slip or speed up")
    # What is coming in, and what Music gives from it, going by.
    step("modulators", "click", "--name", "Modulators", "--exact")
    step("the music", "click", "--name", "Music modulator", "--exact")
    time.sleep(1.5)
    lively = save("music-live", 2)
    picture = next(node for node in find(componentName="Sound picture") if node.get("visible"))["bounds"]
    box = [round(2 * value) for value in (picture["x"], picture["y"], picture["x"] + picture["w"], picture["y"] + picture["h"])]
    drawn = lambda image: sum(1 for value in image.crop(box).convert("L").getdata() if value > 60)
    if drawn(lively) < 800:
        raise RuntimeError("The Music panel should picture what's coming in")
    # A setting changed, what was heard before is still there, only shaped otherwise: every hit of the last seconds.
    line_of_hits = (box[0], box[3] - 50, box[2], box[3])

    def hits_drawn(image):
        """How many times what it gives stands up, across the picture."""
        strip = image.crop(line_of_hits).convert("RGB")
        up = [any(strip.getpixel((x, y))[1] > 150 for y in range(4, 24)) for x in range(strip.width)]
        return sum(1 for before, now in zip(up, up[1:]) if now and not before)

    time.sleep(2.5)
    before = hits_drawn(save("hits-before", 2))
    counts = []
    for value in ("30", "80", "50"):
        step("change the sensitivity", "set-value", next(node["ref"] for node in find(name="Hit sensitivity") if node.get("visible")), value)
        counts.append(hits_drawn(save(f"hits-{value}", 2)))
    step("each the same height", "click", next(node["ref"] for node in find(name="Every hit the same height") if node.get("visible") and node.get("role") != "label"))
    counts.append(hits_drawn(save("hits-even", 2)))
    step("as loud as each is again", "click", next(node["ref"] for node in find(name="Every hit the same height") if node.get("visible") and node.get("role") != "label"))
    print("hits before", before, "after each change", counts)
    if before < 6 or min(counts) < before - 1:
        raise RuntimeError(f"Changing a setting shouldn't lose the hits before it: {before}, then {counts}")
    step("turn it off", "click", "--component-name", "Turn live source on or off")
    expect("It should no longer be said", lambda: not shown("Inputs on") and not shown("Live sound level"))
    time.sleep(.8)
    off = widths(6)
    quiet = save("off", 2)
    if drawn(quiet) > drawn(lively) * .8 and drawn(quiet) > 6000:
        raise RuntimeError("Off, there's nothing to picture")
    print("off", off)
    if max(off) > max(still) + 3:
        raise RuntimeError("Off, it should move nothing")
    step("turn it on", "click", "--component-name", "Turn live source on or off")
    expect("Back on", lambda: shown("Inputs on"))
    step("choose another input", "click", "--component-name", "Live picture")
    time.sleep(.4)
    save("choosing", 2)
    step("choose the side input", "click", "--name", "Side Input", "--role", "menuItem", "--exact")
    expect("The system blocks the side input", lambda: "permission to use the input" in line() if sys.platform == "linux" else "blocking the microphone" in line() and not shown("Inputs on"))
    save("blocked", 2)
    step("another can still be chosen", "click", "--component-name", "Live picture")
    expect("The inputs should be listed", lambda: any(node.get("name") == "Everything playing" for node in find(role="menuItem")))
    step("leave it", "press", "escape")
    session.wait_for_undo("Choose input", 5.0)
    step("undo", "click", "--name", "Undo", "--exact")
    expect("Back to the desk microphone, still on", lambda: line().startswith("Desk Microphone") and shown("Inputs on"))
    step("take its clip away", "press", "backspace", "--class", "MotionTimelineView")
    expect("Nothing uses it, so it goes off", lambda: not shown("Inputs on"))
    step("undo", "click", "--name", "Undo", "--exact")
    time.sleep(1)
    if shown("Inputs on"):
        raise RuntimeError("It should only come on because someone turned it on")
    # Solid shapes too: Bars, which are to begin with, stand up with the drums.
    step("choose the live sound again", "click", "--name", "Sources", "--exact")
    step("open the menu again", "click", "--name", "Add source", "--exact")
    expect("The menu should open again", lambda: any(node.get("name") == "Music" and node.get("role") == "menuItem" for node in find()))
    step("music", "click", "--name", "Music", "--role", "menuItem", "--exact")
    step("bars", "click", "--name", "Bars", "--role", "menuItem", "--exact")
    session.wait_for_undo("Add bars", 10)
    time.sleep(2)
    save("bars-quiet", 2)

    def tops(count=12):
        """How far up the low bars reach, at the left of the Preview, a few times over."""
        result = []
        for index in range(count):
            box = save("tall").crop((700, 80, 780, 570)).convert("L").point(lambda value: 255 if value > 90 else 0).getbbox()
            result.append(box[1] if box else 490)
            time.sleep(.07)
        return result

    quiet = tops(4)
    step("the live sound's clip", "click-xy", 300, 720)
    expect("Its line is back", lambda: line().startswith("Desk Microphone"))
    step("turn it on for the bars", "click", "--component-name", "Turn live source on or off")
    time.sleep(2.5)
    save("bars-live", 2)
    # Long enough to catch a drum near its loudest on a busy computer.
    loud = tops(36)
    print("bars quiet", quiet, "live", loud)
    if min(loud) > min(quiet) - 25:
        raise RuntimeError("The bars should move with the drums")
    # Recorded, it is a song like any other, which the picture follows in its place.
    step("take the bars away", "click-xy", 300, 752)
    step("no bars", "press", "backspace", "--class", "MotionTimelineView")
    step("back to the live sound", "click-xy", 300, 720)
    step("record", "click", "--name", "Record live source", "--exact")
    time.sleep(4)
    if not line().startswith("Recording"):
        raise RuntimeError(f"It should say it's recording, not {line()!r}")
    save("recording", 2)
    step("stop and keep", "click", "--name", "Stop and keep", "--exact")
    session.wait_for_undo("Add Live sound recording", 30)
    step("use it", "click", "--name", "Use in its clips", "--exact")
    session.wait_for_undo("Use Live sound recording", 5)
    expect("The input goes off once nothing uses it", lambda: not shown("Inputs on"))
    time.sleep(1)
    save("recorded", 2)
    step("modulators once more", "click", "--name", "Modulators", "--exact")
    step("to a second in", "click-xy", 257, 635)
    time.sleep(1.5)
    save("recorded-music", 2)
    step("play", "click", "--name", "Play", "--exact")
    time.sleep(.3)
    recorded = widths()
    print("recorded", recorded)
    if max(recorded) < max(still) * 1.4:
        raise RuntimeError("The square should jump with the recording")

    def opening(path):
        step("open another", "drop-files", "--file", path, "--class", "MotionEditor", "--exact")
        time.sleep(1.5)
        if any(node.get("visible") for node in find(name="Discard")):
            step("discard", "click", "--name", "Discard", "--exact")
            time.sleep(1.5)
        # Playing on from the last one, it would go past where things are added.
        if any(node.get("visible") for node in find(name="Pause")):
            step("stop", "click", "--name", "Pause", "--exact")
        step("from the start", "click", "--name", "Go to start", "--exact")

    def add_live(name="Desk Microphone"):
        step("sources", "click", "--name", "Sources", "--exact")
        step("open source menu", "click", "--name", "Add source", "--exact")
        expect("The menu should open", lambda: any(node.get("name") == "Live sound" for node in find(role="menuItem")))
        step("open live sounds", "click", "--name", "Live sound", "--role", "menuItem", "--exact")
        expect("Its inputs should be listed", lambda: any(node.get("name") == name for node in find(role="menuItem")))
        step("add " + name, "click", "--name", name, "--role", "menuItem", "--exact")
        expect("It should be on", lambda: shown("Inputs on"))

    # By itself it moves nothing: what would is one click away.
    opening(app.make({"name": "Plain", "duration": 10, "objects": [{"name": "Square", "generator": "rectangle"}]}, "plain"))
    add_live()
    save("alone", 2)
    step("add a modulator", "click", "--name", "Add one", "--exact")
    expect("A Music modulator should be there to use", lambda: any("Music hits" in str(node.get("name")) for node in find()))
    save("added-modulator", 2)
    if not any(node.get("name") == "Key scale" for node in find()):
        raise RuntimeError("The shape should be selected, for something to drop it on")
    step("save it", "press", "command + s")
    time.sleep(1)
    # Opened again it's off, and says so.
    opening(app.make({"name": "Other", "duration": 5, "objects": [{"name": "Star", "generator": "star"}]}, "other"))
    if shown("Inputs on"):
        raise RuntimeError("Another project has nothing listening")
    opening(str(session.artifact_dir / "plain.osci-motion"))
    if shown("Inputs on"):
        raise RuntimeError("Opening a project should never turn on a microphone")
    save("reopened", 2)
    step("turn it on from there", "click", "--name", "Turn it on", "--exact")
    expect("On again", lambda: shown("Inputs on"))
    # Turned on from Properties instead, it no longer says it's off.
    opening(str(session.artifact_dir / "plain.osci-motion"))
    offered = lambda: any(node.get("name") == "Turn it on" and node.get("visible") for node in find())
    expect("It should offer to turn it on", offered)
    save("offered", 2)
    step("the live sound", "click-xy", 300, 720)
    step("turn it on in Properties", "click", "--component-name", "Turn live source on or off")
    expect("On from there", lambda: shown("Inputs on"))
    expect("It shouldn't still say it's off", lambda: not offered())
    save("offer-gone", 2)
    # Given another input while it's off, it says that one is.
    opening(str(session.artifact_dir / "plain.osci-motion"))
    says = lambda name: any(f"uses {name}, which is off" in f'{node.get("value")} {node.get("name")}' and node.get("visible") for node in find())
    expect("It should say the desk microphone is off", lambda: says("Desk Microphone"))
    step("the live sound again", "click-xy", 300, 720)
    step("the inputs", "click", "--component-name", "Live picture")
    step("choose the music player", "click", "--name", "Music Player", "--role", "menuItem", "--exact")
    expect("It should say the music player is off", lambda: says("Music Player") and offered())
    save("offered-another", 2)
    session.wait_for_undo("Choose input", 5.0)
    step("undo", "click", "--name", "Undo", "--exact")

    # A sound card with more inputs than two: which has something in it can be seen, and clicked.
    opening(app.make({"name": "Card", "duration": 10, "objects": [{"name": "Square", "generator": "rectangle"}]}, "card"))
    add_live("Big Interface")
    chosen = lambda: "".join(str(node.get("title")) for node in find(componentName="Inputs listened to") if node.get("visible"))
    expect("It should say the first two", lambda: chosen() == "1\u20132")
    save("card-silent", 2)
    step("which inputs", "click", "--component-name", "Inputs listened to")
    expect("All sixteen should be there", lambda: sum(1 for node in find() if str(node.get("name")).startswith("Input ") and node.get("visible")) == 16)
    time.sleep(1)
    save("card-inputs", 2)
    command("screenshot", "--target", "window-1", "--source", "component", "--file", session.artifact_dir / "inputs.png", "--no-base64", check=False)
    step("the third", "click", "--name", "Input 3", "--exact")
    expect("Only that one", lambda: chosen() == "3")
    third, fourth = ([node["bounds"] for node in find(name=name)][0] for name in ("Input 3", "Input 4"))
    centre = lambda bounds: (bounds["x"] + bounds["w"] / 2, bounds["y"] + bounds["h"] / 2)
    step("drag across two", "drag-xy", *centre(third), *centre(fourth), "--steps", 6, "--target", "window-1")
    expect("Both of them", lambda: chosen() == "3\u20134")
    step("the third again", "click", "--name", "Input 3", "--exact")
    expect("Only that one again", lambda: chosen() == "3")
    step("close it", "press", "escape")
    save("card-three", 2)
    for _ in range(3): step("undo", "click", "--name", "Undo", "--exact")
    expect("The first two again", lambda: chosen() == "1\u20132")

    # Recorded for longer than the composition lasts, there's a choice.
    opening(app.make({"name": "Short", "duration": 2, "objects": [{"name": "Square", "generator": "rectangle"}]}, "short"))
    add_live()
    step("record on", "click", "--name", "Record live source", "--exact")
    time.sleep(5)
    step("keep it", "click", "--name", "Stop and keep", "--exact")
    session.wait_for_undo("Add Live sound recording", 30)
    step("use the long one", "click", "--name", "Use in its clips", "--exact")
    longer = lambda: [node.get("name") for node in find(role="button") if str(node.get("name")).startswith("Make it 0:") and node.get("visible")]
    expect("It should ask about the rest of it", lambda: bool(longer()))
    save("longer", 2)
    step("make room", "click", "--name", longer()[0], "--exact")
    session.wait_for_undo("Use Live sound recording", 5)
    time.sleep(1)
    save("room", 2)

    # Everything that is on is recorded together, and used with one click and one undo.
    opening(app.make({"name": "Both", "duration": 30, "objects": [{"name": "Square", "generator": "rectangle"}]}, "both"))
    add_live()
    records = lambda: next((str(node.get("text") or node.get("title") or node.get("name")) for node in find(name="Record live source") if node.get("visible")), "")
    print("one", find(name="Record live source"))
    step("sources again", "click", "--name", "Sources", "--exact")
    step("add a webcam too", "click", "--name", "Add source", "--exact")
    step("open webcams", "click", "--name", "Webcam", "--role", "menuItem", "--exact")
    step("the desk camera", "click", "--name", "Desk Camera", "--role", "menuItem", "--exact")
    expect("The webcam should be on", lambda: line().startswith("Desk Camera"))
    time.sleep(1.5)
    save("both-on", 2)
    print("two", find(name="Record live source"))
    step("record both", "click", "--name", "Record live source", "--exact")
    time.sleep(3)
    save("both-recording", 2)
    step("keep both", "click", "--name", "Stop and keep", "--exact")
    expect("Both should be kept", lambda: any(node.get("name") == "Use in their clips" and node.get("visible") for node in find()), 40)
    time.sleep(.5)
    save("both-recorded", 2)
    step("use both", "click", "--name", "Use in their clips", "--exact")
    session.wait_for_undo("Use the recordings", 5)
    time.sleep(1.5)
    save("both-used", 2)
    expect("Nothing live is left", lambda: not shown("Inputs on"))
    step("undo", "click", "--name", "Undo", "--exact")
    session.wait_for_undo("Add Webcam recording" if any("Undo Add Webcam recording" in str(node.get("name")) for node in find()) else "Add Live sound recording", 5)

    # Particles burst at its hits as they come, with the timeline stopped.
    opening(app.make({"name": "Parts", "duration": 10, "objects": [{"name": "Dots", "generator": "particles"}]}, "parts"))
    add_live()
    step("the particles", "click-xy", 300, 690)
    step("burst with it", "click", "--name", "Bursts: With the music", "--exact")
    expect("It should say what they follow", lambda: any(str(node.get("name")).startswith("Bursts: With ") and node.get("toggled", True) for node in find() if node.get("visible")))
    time.sleep(2)
    bursts = []
    for index in range(16):
        picture = save("particles", 2)
        bursts.append(sum(1 for value in picture.crop((1360, 140, 2260, 1160)).convert("L").resize((225, 255)).getdata() if value > 40))
        time.sleep(.09)
    print("particles lit", bursts)
    if max(bursts) < 60 or min(bursts) == max(bursts):
        raise RuntimeError(f"Particles should burst with the kick: {bursts}")

    # Too much to work out as it comes says so, and leads to Record.
    balls = 72
    opening(app.make({"name": "Heavy", "duration": 10, "camera": {"properties": {"position.z": 3}},
                      "objects": [{"name": "Lamp", "generator": "pointLight", "properties": {"position.x": 1.5, "position.y": 2, "position.z": 2, "light.shadows": 100}}]
                      + [{"name": f"Ball {index}", "generator": "sphere", "properties": {"position.x": (index % 6 - 2.5) * .3, "position.y": (index // 6 % 6 - 2.5) * .3, "position.z": -.4 * (index // 36), "generator.radius": .16, "generator.segments": 48, "generator.rings": 24}} for index in range(balls)],
                      "modulators": [{"name": "Music", "waveform": "soundtrack", "band": "bass", "routes": [{"to": f"Ball {index}", "property": "scale.x", "amount": .5} for index in range(balls)]}]}, "heavy"))
    if shown("Live pace"):
        raise RuntimeError("Nothing live is slow yet")
    add_live()
    expect("It should say how fast it goes", lambda: shown("Live pace"), 20)
    save("heavy", 2)
    # In full screen, the bar that comes with the pointer says so, and nothing does without it.
    note = lambda: any(node.get("visible") for node in find(componentName="Full-screen problem"))
    step("full screen", "click", "--name", "Full screen Preview", "--exact")
    time.sleep(4)
    if note():
        raise RuntimeError("Full screen shows only the picture until the pointer moves")
    save("full-bare", 2)
    step("move", "hover", 700, 400)
    step("move on", "hover", 730, 430)
    expect("It should say what's wrong", note, 2)
    save("full-note", 2)
    # It fades while a picture is taken, so again.
    step("back", "hover", 700, 400)
    step("onto it", "hover", 720, 820)
    step("to record from there", "click", "--component-name", "Full-screen problem action")
    expect("Out of full screen, at Record", lambda: any(node.get("name") == "Record live source" and node.get("visible") for node in find()))
    if note():
        raise RuntimeError("It goes with full screen")
    step("why", "click", "--component-name", "Live pace")
    expect("It should say why", lambda: any(node.get("name") == "Go to Record" and node.get("visible") for node in find()))
    step("to record", "click", "--name", "Go to Record", "--exact")
    step("record it", "click", "--name", "Record live source", "--exact")
    expect("Recording should be said at the foot of the window", lambda: any(node.get("title") == "Recording" for node in find(componentName="Inputs on") if node.get("visible")))
    save("heavy-recording", 2)
    step("discard it", "click", "--name", "Discard recording", "--exact")
    step("turn it off", "click", "--component-name", "Turn live source on or off")
    expect("Off, nothing is slow", lambda: not shown("Live pace") and not shown("Inputs on"))
    # Closed unexpectedly with work unsaved: that is said first, then that the live sound is off.
    if sys.platform == "darwin":
        opening(app.make({"name": "Unsaved", "duration": 10, "objects": [{"name": "Square", "generator": "rectangle"}]}, "unsaved"))
        add_live()
        kept = lambda index: session.automation_home_root / f"{index:02d}_motion_live_sound" / "Library/Application Support/osci-render/osci-motion recovery.osci-motion"
        # It's kept every ten seconds.
        time.sleep(12)
        session.stop_app()
        # The next launch has a profile of its own: the work is put there.
        found = kept(session.launch_index + 1)
        found.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(kept(session.launch_index), found)
        app.launch("motion-live-sound", env=ENV)
        command("wait-for-locator", "--class", "MotionEditor", "--exact")
        step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
        time.sleep(2)
        save("reopened-work", 2)
        if not any("Reopened your work" in str(node.get("text") or node.get("name") or node.get("title")) for node in find()):
            raise RuntimeError("The work should be back, and say so")
        if offered() or shown("Inputs on"):
            raise RuntimeError("That the work is back is said first, and nothing listens")
        step("dismiss it", "click", "--component-name", "Dismiss message icon")
        expect("Then it should offer to turn it on", offered)
        save("reopened-offer", 2)
    print("Motion live sound smoke passed")
