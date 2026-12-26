"""The app as a script drives it: started, asked, clicked, pictured and stopped."""
import json
import struct
import subprocess
import time
import wave
from pathlib import Path

from .cli import parse_args
from .platform_support import process_exists
from .session import BrowserSession

# Where the Preview is in a 1440 by 900 window.
PREVIEW = (690, 80, 1120, 570)


def nodes(value):
    """Everything in a snapshot, whatever it is inside."""
    if isinstance(value, dict):
        yield value
        for child in value.values():
            yield from nodes(child)
    elif isinstance(value, list):
        for child in value:
            yield from nodes(child)


def lit(image, box=PREVIEW):
    """How many of a picture's points in `box` are drawn on."""
    return sum(1 for value in image.crop(box).convert("L").getdata() if value > 90)


def write_tone(path, sound, seconds, rate=24000):
    """A sound file of one channel: `sound` gives each sample, from -32768 to 32767."""
    with wave.open(str(path), "wb") as out:
        out.setparams((1, 2, rate, 0, "NONE", ""))
        out.writeframes(b"".join(struct.pack("<h", int(sound(index))) for index in range(round(rate * seconds))))


class Driver:
    """In a `with`, it pictures the app if a step goes wrong, and stops it at the end."""

    def __init__(self):
        self.session = BrowserSession(parse_args())
        if self.session.build_app_requested:
            self.session.build_app()
        if not self.session.find_jucewright():
            self.session.build_jucewright()
        self.keep = self.session.keep_app

    @classmethod
    def start(cls, label, env=None):
        driver = cls()
        driver.launch(label, env)
        return driver

    def launch(self, label, env=None):
        # Whatever is left open at the end, one still open from before is stopped.
        self.session.keep_app = False
        self.session.launch_app(label, env=env)
        self.session.keep_app = self.keep

    def __enter__(self):
        return self

    def __exit__(self, kind, error, trace):
        try:
            if kind is not None:
                self.command("screenshot", "--file", self.session.artifact_dir / "failed.png", check=False)
        finally:
            if not self.keep:
                self.session.stop_app()

    def command(self, *args, check=True):
        """What Jucewright answers; when it fails, all it said."""
        result = subprocess.run(self.session.cli(*[str(arg) for arg in args]), capture_output=True, text=True)
        if check and result.returncode != 0:
            raise RuntimeError(f"{args}: {result.stdout}{result.stderr}")
        return result.stdout

    def ask_to_quit(self):
        """Quits as Cmd+Q does, this copy of the app and no other. macOS only."""
        script = f"ObjC.import('AppKit'); $.NSRunningApplication.runningApplicationWithProcessIdentifier({int(self.session.app_pid)}).terminate"
        subprocess.run(["osascript", "-l", "JavaScript", "-e", script], check=True, capture_output=True)

    def running(self):
        return process_exists(self.session.app_pid)

    def step(self, label, *args):
        if not self.session.run_step(label, self.session.cli(*[str(arg) for arg in args])):
            raise RuntimeError(label)

    def find_all(self, predicate=None, **wanted):
        """Every component `predicate` holds for, whose keys are as `wanted`."""
        shown = nodes(json.loads(self.command("snapshot", "--json", "--full")))
        return [node for node in shown if all(node.get(key) == value for key, value in wanted.items()) and (predicate is None or predicate(node))]

    def find(self, predicate=None, **wanted):
        """The first of them, or None."""
        return next(iter(self.find_all(predicate, **wanted)), None)

    def expect(self, what, test, seconds=8):
        """Waits until `test` holds."""
        end = time.monotonic() + seconds
        while not test():
            if time.monotonic() > end:
                raise RuntimeError(what)
            time.sleep(.2)

    def save(self, name, scale=None):
        """A picture of the window, kept with the run's others."""
        from PIL import Image
        path = self.session.artifact_dir / f"{name}.png"
        self.command("screenshot", "--file", path, *(["--scale", scale] if scale else []))
        return Image.open(path).convert("RGB")

    def make(self, recipe, name):
        """A project made from a recipe, as `osci-motion make` makes it."""
        source = self.session.artifact_dir / f"{name}.recipe.json"
        project = self.session.artifact_dir / f"{name}.osci-motion"
        source.write_text(json.dumps(recipe))
        app = Path(self.session.app_path)
        executable = app / "Contents/MacOS" / app.stem if app.suffix == ".app" else app
        subprocess.run([str(executable), "make", str(source), f"--out={project}"], check=True, capture_output=True)
        return project
