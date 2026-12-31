#!/usr/bin/env python3
"""What needs someone comes on a card under the timeline, which gives up the room while the rest of the window stays
put: an offer stays until it is used, closed or no longer so, a problem goes before it and counts it, and a hint goes
by itself. It keeps out of the way of the export's line, an import's progress and the pointer, and waits for full
screen to end. The inputs are made up, so nobody is asked anything."""
import math
import time
from jucewright_osci_browser.driver import Driver, write_tone

app = Driver()
session, command, step, find, expect, save = app.session, app.command, app.step, app.find_all, app.expect, app.save
folder = session.artifact_dir
folder.mkdir(parents=True, exist_ok=True)
heard = folder / "heard.wav"
write_tone(heard, lambda i: 26000 * math.exp(-(i % 12000) / 24000 * 16) * math.sin(2 * math.pi * 55 * (i % 12000) / 24000), 10)
exported = folder / "long.wav"
ENV = {"OSCI_MOTION_AUTOMATION_SOUND": str(heard), "OSCI_MOTION_EXPORT_FILE": str(exported)}
app.launch("motion-message-card", env=ENV)
ROOM = 40


def empty(name):
    """A model with nothing in it to draw."""
    path = folder / name
    path.write_text("# nothing here\nv 0 0 0\n")
    return path


def shown(**wanted):
    return next((node for node in find(**wanted) if node.get("visible")), None)


def said():
    """What the card says, or nothing."""
    words = shown(componentName="Message") if shown(componentName="Message card") else None
    return words["title"] if words else ""


def bounds(**wanted):
    box = shown(**wanted)["bounds"]
    return box["x"], box["y"], box["w"], box["h"]


def places():
    """Where everything but the timeline's foot is."""
    return {name: bounds(**{key: name}) for key, name in (("name", "Play"), ("class", "MotionViewport"), ("class", "VisualiserComponent"), ("componentName", "Motion assets")) if shown(**{key: name})}


def timeline_foot():
    _, y, _, h = bounds(**{"class": "MotionTimelineView"})
    return y + h


def drop(path):
    step("drop " + path.name, "drop-files", "--file", path, "--class", "MotionEditor", "--exact")


def add_live():
    step("open source menu", "click", "--name", "Add source", "--exact")
    expect("The menu should open", lambda: any(node.get("name") == "Live sound" for node in find()))
    step("open live sounds", "click", "--name", "Live sound", "--role", "menuItem", "--exact")
    time.sleep(.4)
    step("add the desk microphone", "click", "--name", "Desk Microphone", "--role", "menuItem", "--exact")


def close():
    step("close it", "click", "--component-name", "Close message")


def gone():
    return shown(componentName="Message card") is None


def picture(name):
    time.sleep(1)
    save(name, 2)


def size(width, height):
    step("resize workspace", "resize-window", "--w", width, "--h", height)
    time.sleep(.6)


def nothing_overlaps():
    foot = timeline_foot()
    x, y, w, h = bounds(componentName="Message card")
    below = shown(componentName="Import progress")
    floor = below["bounds"]["y"] if below else bounds(componentName="Status message")[1]
    window = bounds(**{"class": "MotionEditor"})[2]
    if y < foot or y + h > floor or x + w > window:
        raise RuntimeError(f"The card should stand between the timeline ({foot}) and what is under it ({floor}): {x, y, w, h}")


LONG = "Night drive through the old town, long version with the second verse, final mix 3 (2).obj"

with app:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    size(1440, 900)
    objects = [{"name": f"Shape {index}", "generator": "rectangle", "track": f"Layer {index}", "properties": {"scale.x": .1 * index, "scale.y": .1 * index}} for index in range(1, 9)]
    project = app.make({"name": "Cards", "duration": 10, "objects": objects}, "cards")
    drop(project)
    expect("The project should open", lambda: any(node.get("name") == "Rectangle" for node in find()))
    time.sleep(1)
    before, foot = places(), timeline_foot()
    if len(before) < 3:
        raise RuntimeError(f"Not enough found to compare: {before}")

    # An offer, and what makes it go.
    add_live()
    expect("It should offer what follows it", lambda: "A Music modulator" in said())
    offer = said()
    picture("offer")
    if places() != before:
        raise RuntimeError(f"Only the timeline should give way: {before}, then {places()}")
    if timeline_foot() != foot - ROOM:
        raise RuntimeError(f"The timeline should be {ROOM} shorter: {foot}, then {timeline_foot()}")
    nothing_overlaps()
    time.sleep(6)
    if said() != offer:
        raise RuntimeError("An offer should stay")
    step("undo", "click", "--name", "Undo", "--exact")
    expect("Undone, it is no longer so", gone)
    expect("The timeline has its room back", lambda: timeline_foot() == foot)
    step("redo", "click", "--name", "Redo", "--exact")
    expect("Back, but off: it says so instead", lambda: "which is off" in said())
    step("undo again", "click", "--name", "Undo", "--exact")
    expect("And not once nothing uses it", gone)

    # A problem goes first, and closing it shows the offer.
    add_live()
    expect("Offered again", lambda: "A Music modulator" in said())
    drop(empty("street lamp.obj"))
    expect("The problem should go first, and name the file", lambda: "street lamp.obj" in said(), 20)
    print(said())
    picture("problem")
    if shown(componentName="Message action"):
        raise RuntimeError("The offer's button should wait with it")
    # Again, it is the same one; under the pointer, nothing new comes.
    drop(empty("street lamp.obj"))
    time.sleep(2)
    x, y, w, h = bounds(componentName="Message")
    step("over the card", "hover", round(x + w / 2), round(y + h / 2))
    drop(empty("bench.obj"))
    time.sleep(2.5)
    if "street lamp.obj" not in said():
        raise RuntimeError(f"Nothing new should come under the pointer: {said()}")
    step("away from it", "hover", 700, 300)
    expect("It comes once the pointer has gone", lambda: "bench.obj" in said())
    close()
    expect("The other problem next", lambda: "street lamp.obj" in said())
    step("away again", "hover", 700, 300)
    close()
    expect("Then the offer", lambda: "A Music modulator" in said())
    step("add what it offers", "click", "--component-name", "Message action")
    expect("Used, it goes", gone)
    expect("It did what it said", lambda: any(str(node.get("name")).startswith("Music hits 1") for node in find()))

    # A hint, over anything only by the way.
    step("nothing chosen", "click-xy", 1300, 850)
    step("nothing to duplicate", "press", "command + d", "--class", "MotionTimelineView")
    expect("It should say what to do", lambda: said() == "Select clips to duplicate them.")
    started = time.monotonic()
    if shown(componentName="Close message"):
        raise RuntimeError("A hint goes by itself")
    save("hint", 2)
    expect("A hint goes after about 6 seconds", gone, 9)
    if time.monotonic() - started < 3.5:
        raise RuntimeError("A hint should stay long enough to be read")

    # A very long name.
    drop(empty(LONG))
    expect("It should say which", lambda: LONG in said(), 20)
    picture("long-name")
    step("nothing to duplicate", "press", "command + d", "--class", "MotionTimelineView")
    time.sleep(.6)
    if LONG not in said() or not any("Select clips to duplicate" in str(node.get(key)) for node in find(componentName="Status message") for key in ("name", "text", "value")):
        raise RuntimeError("Behind a problem, a hint is said in the bar")
    size(1100, 700)
    nothing_overlaps()
    picture("long-name-smallest")
    # The keyboard reaches it, and Esc closes it.
    step("close it from the keyboard", "press", "escape", "--component-name", "Close message")
    expect("Esc closes it", gone)
    small = places()
    drop(empty("street lamp.obj"))
    expect("It should come in the smallest window too", lambda: "street lamp.obj" in said(), 20)
    if places() != small:
        raise RuntimeError("Only the timeline should give way in the smallest window")
    nothing_overlaps()
    close()
    expect("Closed", gone)
    size(1440, 900)

    # Opened again, the live sound is off: turned on elsewhere, the offer to goes.
    step("save", "press", "command + s", "--class", "MotionEditor")
    time.sleep(1)
    drop(project)
    expect("It should offer to turn it on", lambda: "which is off" in said(), 20)
    drop(empty("street lamp.obj"))
    expect("A problem first", lambda: "street lamp.obj" in said(), 20)
    size(1100, 700)
    nothing_overlaps()
    picture("smallest")
    size(1440, 900)
    step("the Graph", "click", "--name", "Graph", "--class", "osci::TabBar::Tab", "--exact")
    picture("graph")
    if places() != before and len(places()) == len(before):
        raise RuntimeError("Only the Graph should give way")
    step("the timeline", "click", "--name", "Timeline", "--class", "osci::TabBar::Tab", "--exact")
    close()
    expect("The offer again", lambda: "which is off" in said())

    # Full screen covers it: a problem is told of there, an offer is not, and neither is lost.
    step("full screen", "click", "--name", "Full screen Preview", "--exact")
    time.sleep(1)
    drop(empty("bench.obj"))
    time.sleep(2)
    step("move", "hover", 700, 400)
    step("move on", "hover", 730, 430)
    expect("Full screen should say what's wrong", lambda: shown(componentName="Full-screen problem"), 4)
    save("full-screen", 2)
    step("leave it", "press", "escape", "--class", "VisualiserComponent")
    expect("Back, it waits there", lambda: "bench.obj" in said())
    picture("after-full-screen")
    close()
    expect("And the offer after it", lambda: "which is off" in said())
    step("choose the live sound", "click", "--name", "Sources", "--exact")
    step("turn it on elsewhere", "click", "--name", "Live sound 2", "--role", "listItem", "--exact", "--position", "60,20")
    step("turn it on elsewhere", "click", "--component-name", "Turn live source on or off")
    expect("On already, there is nothing to offer", gone)

    # Above an import's progress.
    slow = folder / "Slow.lua"
    slow.write_text("local n = 0; for i = 1, 4000 do n = n + math.sin(i) end; return {0.7*math.cos(phase)+n*0, 0.7*math.sin(phase)}")
    drop(empty("street lamp.obj"))
    expect("A problem", lambda: "street lamp.obj" in said(), 20)
    drop(slow)
    command("wait-for-locator", "--name", "Bake duration", "--exact")
    step("bake it", "click", "--name", "Bake source", "--class", "juce::TextButton", "--exact")
    expect("The import's progress shows", lambda: shown(componentName="Import progress"), 20)
    nothing_overlaps()
    save("importing", 2)
    nothing_overlaps()
    if shown(componentName="Import progress"):
        step("stop it", "click", "--component-name", "Cancel import")
    expect("The import is over", lambda: shown(componentName="Import progress") is None, 60)
    if "street lamp.obj" not in said():
        raise RuntimeError("What it says should outlast another file's import")

    # An export's line and its Cancel stay in the bar while an import fails.
    step("save", "press", "command + s", "--class", "MotionEditor")
    time.sleep(1)
    another = app.make({"name": "Long export", "duration": 8000, "sampleRate": 192000, "objects": [{"name": "Star", "generator": "star"}]}, "long")
    drop(another)
    expect("Another project, and what was said of the last goes", lambda: gone() and any(node.get("name") == "Star" for node in find(role="listItem")), 20)
    step("open file menu", "click", "--name", "File", "--exact", "--role", "menuItem")
    step("export", "click", "--name", "Export audio...", "--exact")
    step("start", "click", "--name", "Choose file and export...", "--exact")
    exporting = lambda: any("Exporting" in str(node.get(key)) for node in find(componentName="Status message") for key in ("name", "text", "value"))
    expect("It should be exporting", exporting, 20)
    drop(empty("street lamp.obj"))
    expect("The import fails", lambda: "street lamp.obj" in said(), 20)
    picture("during-export")
    if not exporting() or not shown(componentName="Status action"):
        raise RuntimeError("The export's line and Cancel should stay")
    step("cancel", "click", "--component-name", "Status action")
    expect("Cancelled", lambda: not exporting(), 20)
    if "street lamp.obj" not in said():
        raise RuntimeError("Nothing said in the bar should take the card away")
    print("Messages come on their card, in turn, and go when they should.")
