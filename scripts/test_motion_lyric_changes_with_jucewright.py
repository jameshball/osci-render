#!/usr/bin/env python3
"""How lyrics change from line to line: chosen in Properties, seen part way through a change, undone."""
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
session.launch_app("motion-lyric-changes")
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
    command("screenshot", "--file", path)
    return Image.open(path).convert("RGB")


def lit(image, box=(690, 80, 1120, 570)):
    return sum(1 for value in image.crop(box).convert("L").getdata() if value > 90)


words = session.artifact_dir / "Paper boats.lrc"
words.write_text("[00:01.00]Fold the paper\n[00:03.00]City rain\n[00:05.00]\n", encoding="utf-8")

try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("resize workspace", "resize-window", "--w", 1440, "--h", 900)
    step("import the words", "drop-files", "--file", words, "--class", "MotionEditor", "--exact")
    session.wait_for_undo("Import source", 20)
    command("wait-for-locator", "--component-name", "lyrics.in", "--exact")
    step("to the first line", "press", "Home", "--class", "MotionTimelineView")
    field = ("--component-name", "lyrics.in", "--exact")
    step("take a second", "set-value", *field, "1")
    session.wait_for_undo("Change In time")
    # The ruler, from the names' edge at 187; half way through the first line coming.
    step("into the first line", "click-xy", 187 + round(1.5 * 70), 635)
    time.sleep(1.5)
    save("properties")
    amounts = {}
    for name in ("Cut", "Type", "Draw", "Morph", "Fade"):
        step(name, "click", "--name", "Lines: " + name, "--exact")
        time.sleep(1.5)
        amounts[name] = lit(save("coming-" + name))
        step("between two lines", "click-xy", 187 + round(3.5 * 70), 635)
        time.sleep(1.5)
        save("between-" + name)
        step("back", "click-xy", 187 + round(1.5 * 70), 635)
    print(amounts)
    if not amounts["Type"] < amounts["Cut"] * .7 or not amounts["Draw"] < amounts["Cut"] * .7:
        raise RuntimeError(f"Half typed or drawn should be about half there: {amounts}")
    step("cut again", "click", "--name", "Lines: Cut", "--exact")
    session.wait_for_undo("Change how lines come and go")
    step("undo", "click", "--name", "Undo", "--exact")
    command("wait-for-locator", "--component-name", "lyrics.out", "--exact")
    # Words not sung yet are dimmer: the second line's last, soon after it starts.
    step("cut, to see it alone", "click", "--name", "Lines: Cut", "--exact")
    step("just into the second line", "click-xy", 187 + round(3.2 * 70), 635)
    time.sleep(1.5)
    whole = lit(save("all-as-bright"))
    step("words wait", "set-value", "--component-name", "lyrics.unsung", "--exact", "25")
    session.wait_for_undo("Change Unsung words")
    time.sleep(1.5)
    waiting = lit(save("one-word-sung"))
    print(whole, waiting)
    if not waiting < whole * .8:
        raise RuntimeError(f"Unsung words should be dimmer: {waiting} of {whole}")
    print("Motion lyric changes smoke passed")
except Exception:
    save("failed")
    raise
finally:
    if not keep:
        session.stop_app()
