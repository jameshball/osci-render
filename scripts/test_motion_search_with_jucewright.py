#!/usr/bin/env python3
"""Search in osci-motion: effects on clips, right-click actions, values shown
and typed, and the local log of searches that found nothing."""
import json
import subprocess
import time
from jucewright_osci_browser.cli import parse_args
from jucewright_osci_browser.session import BrowserSession

session = BrowserSession(parse_args())
if session.build_app_requested:
    session.build_app()
if not session.find_jucewright():
    session.build_jucewright()
keep = session.keep_app
session.keep_app = False
session.launch_app("motion-search")
session.keep_app = keep
shots = session.artifact_dir


def command(*args):
    return subprocess.run(session.cli(*args), capture_output=True, text=True, check=True).stdout


def step(label, *args):
    if not session.run_step(label, session.cli(*args)):
        raise RuntimeError(label)


def nodes():
    tree = json.loads(command("snapshot", "--json", "--full", "--include-hidden"))
    stack = [tree]
    while stack:
        node = stack.pop()
        if isinstance(node, dict):
            yield node
            stack.extend(node.values())
        elif isinstance(node, list):
            stack.extend(node)


def shown(name):
    return any(node.get("name") == name and node.get("visible", True) for node in nodes())


def value_of(name):
    for node in nodes():
        if node.get("componentName") == name:
            return str(node.get("value") or node.get("name") or "")
    return None


def wait_until(check, what, timeout=10.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if check():
            return
        time.sleep(0.15)
    raise RuntimeError("Timed out waiting for " + what)


def search(text):
    step("search " + text, "fill", "--class", "motion::ui::SearchField::Field", "--exact", text)
    # Typing pauses are searched once, a moment after.
    time.sleep(0.4)


def results_shot(name):
    windows = json.loads(command("windows", "--json"))
    listed = windows.get("windows", windows) if isinstance(windows, dict) else windows
    for window in listed:
        if window.get("title") == "Search results":
            step("screenshot " + name, "screenshot", "--target", window["id"], "--file", shots / (name + ".png"))
            return
    raise RuntimeError("No search results window for " + name + ": " + json.dumps(windows)[:2000])


def run_first():
    step("return", "press", "return", "--class", "motion::ui::SearchField::Field", "--exact")
    time.sleep(0.5)


def close_search():
    for _ in range(2):
        step("escape", "press", "escape", "--class", "motion::ui::SearchField::Field", "--exact")
        time.sleep(0.2)


try:
    command("wait-for-locator", "--class", "MotionEditor", "--exact")
    step("size workspace", "resize-window", "--w", 1440, "--h", 900)
    source = session.artifact_dir / "Title.txt"
    source.write_text("MOTION")
    step("import source", "drop-files", "--file", source, "--class", "MotionEditor", "--exact")
    session.wait_for_undo("Import source")
    # The project's own objects are found by name: selecting the clip.
    search("title.txt")
    run_first()

    # An effect added through search, then found again from elsewhere.
    search("add bulge")
    run_first()
    wait_until(lambda: shown("Bulge effect"), "the Bulge effect's card")
    search("composition settings")
    run_first()
    wait_until(lambda: not shown("Bulge effect"), "the composition's Properties")
    search("where did my bulge go")
    results_shot("search-effect-instance")
    run_first()
    wait_until(lambda: shown("Bulge effect"), "the Bulge effect shown again")

    # Right-click actions of the selection.
    search("replace with file")
    results_shot("search-context-action")
    close_search()
    search("remove bulge")
    results_shot("search-context-remove")
    run_first()
    session.wait_for_undo("Remove effect")
    wait_until(lambda: not shown("Bulge effect"), "the Bulge effect removed")

    # Values shown, and typed.
    search("tempo")
    results_shot("search-value-shown")
    close_search()
    search("tempo 90")
    results_shot("search-value-typed")
    run_first()
    command("wait-for-value", "--component-name", "Project tempo", "--value", "90 BPM", "--timeout-ms", 5000)
    session.wait_for_undo("Change tempo")
    search("go to 0:02")
    results_shot("search-seek")
    run_first()
    command("wait-for-value", "--component-name", "Timeline position", "--value", "2.000s", "--timeout-ms", 5000)
    search("persistence 1.5")
    results_shot("search-scope-value")
    run_first()
    session.wait_for_undo("Change Persistence")

    # A search that finds nothing is kept on this computer, with what ran next.
    search("zzqx qvvj")
    results_shot("search-nothing")
    search("show sources")
    run_first()
    logs = list(session.automation_home_root.rglob("osci-motion search misses.jsonl"))
    assert logs, "no miss log"
    entries = [json.loads(line) for line in logs[0].read_text().splitlines() if line.strip()]
    misses = [entry for entry in entries if entry.get("query") == "zzqx qvvj"]
    assert misses, entries
    assert misses[-1].get("next") == "Show Sources" and misses[-1].get("nextFrom") == "search", misses[-1]
    assert any(entry.get("query") == "replace with file" for entry in entries), entries
    step("final screenshot", "screenshot", "--file", shots / "search-final.png")
    print("Search effect instances, right-click actions, values and the miss log passed", flush=True)
finally:
    session.stop_app()
