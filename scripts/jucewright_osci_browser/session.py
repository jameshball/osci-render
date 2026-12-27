from __future__ import annotations

import argparse
import contextlib
import datetime as dt
import json
import os
import platform
import re
import shutil
import signal
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from pathlib import Path

from .errors import StepError
from .platform_support import (
    default_app_executable,
    default_app_path,
    default_build_dir,
    executable_name,
    is_executable,
    is_linux,
    is_macos,
    is_windows,
    process_exists,
    user_cache_root,
)
from .utils import slug


class BrowserSession:
    def __init__(self, args: argparse.Namespace, root_dir: Path | None = None):
        self.root_dir = root_dir or Path(__file__).resolve().parents[2]
        self.session = args.session or os.environ.get("SESSION", "osci-render")
        self.session_timeout_seconds = int(os.environ.get("SESSION_TIMEOUT_SECONDS", "120"))

        default_artifact_root = user_cache_root() / "osci-render" / "osci-render-jucewright-automation"
        artifact_root = Path(os.environ.get("AUTOMATION_ARTIFACT_ROOT", default_artifact_root))
        default_artifact_dir = artifact_root / "browse" / dt.datetime.now().strftime("%Y%m%d-%H%M%S")
        self.artifact_dir = Path(args.artifact_dir or os.environ.get("ARTIFACT_DIR", default_artifact_dir)).resolve()
        self.recording_dir = Path(os.environ.get("RECORDING_DIR", self.artifact_dir / "recordings")).resolve()
        self.automation_home_root = Path(os.environ.get("AUTOMATION_HOME_ROOT", self.artifact_dir / "home")).resolve()
        self.source_home = Path(os.environ.get("SOURCE_HOME", Path.home())).resolve()

        app_path_env = os.environ.get("APP_PATH") or os.environ.get("APP_BUNDLE")
        self.app_path = Path(args.app_path or app_path_env or default_app_path(self.root_dir)).resolve()
        self.app_name = self.app_path.stem
        self.app_executable = Path(args.app_executable or os.environ.get("APP_EXECUTABLE", default_app_executable(self.app_path))).resolve()
        self.audio_output = (args.audio_output or os.environ.get("AUTOMATION_AUDIO_OUTPUT", "")).strip() or None
        self.jucewright = Path(args.jucewright or os.environ.get("JUCEWRIGHT", "")).resolve() if (args.jucewright or os.environ.get("JUCEWRIGHT")) else None
        self.jucewright_build_dir = Path(os.environ.get("JUCEWRIGHT_BUILD_DIR", default_build_dir())).resolve()

        self.build_app_requested = args.build_app
        self.quick = args.quick
        self.legal_only = getattr(args, 'legal_only', False)
        self.installer_legal_only = getattr(args, 'installer_legal_only', False)
        self.window_width = args.window_width
        self.window_height = args.window_height
        self.keep_app = args.keep_app
        self.include_native = args.native_dialogs
        self.step = 0
        self.launch_index = 0
        self.app_pid: int | None = None
        self.failures: list[str] = []
        self.optional_failures: list[str] = []
        self.fixture_dir = self.artifact_dir / "fixtures"

        self.artifact_dir.mkdir(parents=True, exist_ok=True)
        self.recording_dir.mkdir(parents=True, exist_ok=True)
        self.automation_home_root.mkdir(parents=True, exist_ok=True)

    def log(self, message: str) -> None:
        print(f"[browse-osci-render] {message}", flush=True)

    def jw(self, *args: object) -> list[str]:
        if self.jucewright is None:
            raise StepError("jucewright executable has not been resolved")
        return [str(self.jucewright), *[str(arg) for arg in args]]

    def cli(self, *args: object) -> list[str]:
        # On Linux, Jucewright's OpenGL framebuffer capture deadlocks with the
        # GL render thread (a blocking OpenGLContext::execute from the message
        # thread while renderFrame waits for the message lock). The window is
        # taken from the screen instead, where there are the tools for it and
        # the screen is as big as it is; a part of it isn't.
        if is_linux() and args and str(args[0]) == "screenshot":
            taken = self.linux_screenshot([str(arg) for arg in args])
            if taken is not None:
                return taken
            print("[browse-osci-render] screenshot skipped on Linux (OpenGL capture deadlock)", flush=True)
            return self.jw("-s", self.session, "wait", "--ms", "1")
        return self.jw("-s", self.session, *args)

    def linux_screenshot(self, args: list[str]) -> list[str] | None:
        """What takes a picture of the app's biggest window, or None."""
        if "--file" not in args or "--class" in args or self.app_pid is None or not (shutil.which("xdotool") and shutil.which("import")):
            return None
        sizes = {}
        for window in subprocess.run(["xdotool", "search", "--onlyvisible", "--pid", str(self.app_pid)], capture_output=True, text=True).stdout.split():
            shape = dict(line.split("=") for line in subprocess.run(["xdotool", "getwindowgeometry", "--shell", window], capture_output=True, text=True).stdout.split() if "=" in line)
            sizes[window] = int(shape.get("WIDTH", 0)) * int(shape.get("HEIGHT", 0))
        if not sizes:
            return None
        resize = ["-resize", f"{float(args[args.index('--scale') + 1]) * 100}%"] if "--scale" in args else []
        return ["import", "-window", max(sizes, key=sizes.get), *resize, args[args.index("--file") + 1]]

    def call(self, command: list[str], stdin: str | None = None) -> str:
        completed = subprocess.run(command, cwd=self.root_dir, input=stdin, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if completed.stdout:
            print(completed.stdout, end="")
        if completed.returncode != 0:
            raise StepError(f"command exited {completed.returncode}: {' '.join(command)}")
        return completed.stdout

    def call_to_file(self, command: list[str], stdout_file: Path, stderr_file: Path | None = None, stdin: str | None = None) -> bool:
        stdout_file.parent.mkdir(parents=True, exist_ok=True)
        if stderr_file is not None:
            stderr_file.parent.mkdir(parents=True, exist_ok=True)

        with stdout_file.open("w", encoding="utf-8") as out:
            if stderr_file is None:
                completed = subprocess.run(command, cwd=self.root_dir, input=stdin, text=True, stdout=out, stderr=subprocess.STDOUT)
            else:
                with stderr_file.open("w", encoding="utf-8") as err:
                    completed = subprocess.run(command, cwd=self.root_dir, input=stdin, text=True, stdout=out, stderr=err)

        return completed.returncode == 0

    def next_step_file(self, label: str, prefix: str = "", suffix: str = ".log") -> Path:
        self.step += 1
        stem = f"{self.step:03d}_{prefix + '_' if prefix else ''}{slug(label)}"
        return self.artifact_dir / f"{stem}{suffix}"

    def step_action(self, label: str, action, required: bool, prefix: str = "", suffix: str = ".log") -> bool:
        file = self.next_step_file(label, prefix, suffix)
        verb = "RUN" if required else "TRY"
        self.log(f"{verb} {label}")

        try:
            with file.open("w", encoding="utf-8") as out, contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
                if callable(action):
                    result = action()
                    if isinstance(result, str):
                        print(result, end="" if result.endswith("\n") else "\n")
                else:
                    self.call([str(part) for part in action])
        except Exception as exc:
            status = getattr(exc, "returncode", 1)
            if required:
                self.log(f"FAIL {label} -> {file}")
                self.failures.append(f"{label} (exit {status}): {file}")
            else:
                self.log(f"SKIP/FAIL optional {label} -> {file}")
                self.optional_failures.append(f"{label} (exit {status}): {file}")
            return False

        self.log(f"OK  {label} -> {file}")
        return True

    def hover_selected_source(self) -> None:
        """Moves the pointer over the source selected in Sources: its edit
        button shows, with the +, on the row under the pointer."""
        tree = json.loads(subprocess.run(self.cli("snapshot", "--json", "--full"), capture_output=True, text=True, check=True).stdout)

        def find(node, inside=False):
            if isinstance(node, list):
                for child in node:
                    found = find(child, inside)
                    if found is not None:
                        return found
                return None
            if not isinstance(node, dict):
                return None
            inside = inside or node.get("componentId") == "motion.assets" or node.get("componentID") == "motion.assets" or node.get("id") == "motion.assets"
            if inside and node.get("role") == "listItem" and node.get("selected"):
                return node
            for value in node.values():
                if isinstance(value, (dict, list)):
                    found = find(value, inside)
                    if found is not None:
                        return found
            return None

        row = find(tree)
        if row is None:
            raise StepError("No source is selected in Sources")
        bounds = row["bounds"]
        subprocess.run(self.cli("mouse-move", bounds["x"] + bounds["w"] // 3, bounds["y"] + bounds["h"] // 2), capture_output=True, text=True, check=True)
        time.sleep(.2)

    def wait_for_undo(self, description: str, timeout: float = 10.0) -> None:
        """Waits for the undo button's description, shown or not: osci-motion
        hides it in narrow windows rather than wrapping it."""
        wanted = "Undo " + description
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            result = subprocess.run(self.cli("snapshot", "--json", "--full", "--include-hidden"), capture_output=True, text=True)
            stack = []
            try:
                stack = [json.loads(result.stdout)]
            except ValueError:
                pass
            while stack:
                node = stack.pop()
                if isinstance(node, dict):
                    if node.get("name") == wanted and node.get("role") == "label":
                        return
                    stack.extend(node.values())
                elif isinstance(node, list):
                    stack.extend(node)
            time.sleep(0.1)
        raise RuntimeError("Timed out waiting for " + wanted)

    def set_clip_duration(self, text: str) -> None:
        """Types the selected clip's duration in Properties. A new still clip
        runs to the composition's end; tests that click by position shorten it."""
        self.run_step("edit clip duration", self.cli("dblclick", "--component-name", "Clip duration"))
        self.run_step("select clip duration", self.cli("press", "command + a"))
        for key in text:
            self.run_step("type " + key, self.cli("press", key))
        self.run_step("commit clip duration", self.cli("press", "return"))
        self.wait_for_undo("Change clip timing")

    def run_step(self, label: str, action) -> bool:
        return self.step_action(label, action, True)

    def try_step(self, label: str, action) -> bool:
        return self.step_action(label, action, False, "optional")

    def optional_failure(self, label: str, message: str) -> None:
        file = self.next_step_file(label, "optional")
        file.write_text(message + "\n", encoding="utf-8")
        self.log(f"SKIP/FAIL optional {label} -> {file}")
        self.optional_failures.append(f"{label} (exit 1): {file}")

    def die(self, message: str) -> None:
        raise StepError(message)

    def find_jucewright(self) -> bool:
        if self.jucewright is not None and is_executable(self.jucewright):
            return True

        exe = executable_name("jucewright")
        candidates = [
            self.jucewright_build_dir / "jucewright_cli_artefacts" / exe,
            self.jucewright_build_dir / "jucewright_cli_artefacts" / "Debug" / exe,
            self.jucewright_build_dir / "jucewright_cli_artefacts" / "Release" / exe,
            self.root_dir / "modules" / "jucewright" / "build" / "jucewright_cli_artefacts" / exe,
            self.root_dir / "modules" / "jucewright" / "build" / "jucewright_cli_artefacts" / "Debug" / exe,
            self.root_dir / "modules" / "jucewright" / "build" / "jucewright_cli_artefacts" / "Release" / exe,
        ]

        for candidate in candidates:
            if is_executable(candidate):
                self.jucewright = candidate
                return True

        for search_root in [self.jucewright_build_dir, self.root_dir / "modules" / "jucewright"]:
            if not search_root.exists():
                continue
            for candidate in search_root.rglob(exe):
                if is_executable(candidate):
                    self.jucewright = candidate
                    return True

        return False

    def build_jucewright(self) -> None:
        jobs = str(os.cpu_count() or 4)
        self.log(f"Building jucewright in {self.jucewright_build_dir}")
        subprocess.check_call([
            "cmake",
            "-S",
            str(self.root_dir / "modules" / "jucewright"),
            "-B",
            str(self.jucewright_build_dir),
            "-DCMAKE_BUILD_TYPE=Debug",
            "-DJUCEWRIGHT_BUILD_CLI=ON",
            "-DJUCEWRIGHT_BUILD_TESTS=OFF",
        ], cwd=self.root_dir)
        subprocess.check_call([
            "cmake",
            "--build",
            str(self.jucewright_build_dir),
            "--target",
            "jucewright_cli",
            "--config",
            "Debug",
            "--parallel",
            jobs,
        ], cwd=self.root_dir)
        # The session uses the executable just built from here on.
        self.jucewright = None
        if not self.find_jucewright():
            raise StepError(f"jucewright was built but not found in {self.jucewright_build_dir}")

    def open_project(self, path, editor_class: str = "MotionEditor") -> None:
        """Opens a project in the running app: as Finder does on macOS, by dropping
        the file on the editor elsewhere (the editor opens dropped projects). With
        another copy of the app already open (the user's own), macOS would hand the
        file to that one, so it is dropped here too."""
        others = set(self.app_pids()) - {self.app_pid} if is_macos() else set()
        if is_macos() and not others:
            # open -a hands the file to the running instance only once macOS
            # has registered it; before then it starts a second, ordinary copy
            # of the app (which takes focus and the user's own profile).
            if self.app_pid is not None:
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline:
                    found = subprocess.run(["lsappinfo", "find", f"pid={self.app_pid}"], capture_output=True, text=True).stdout
                    if found.strip():
                        break
                    time.sleep(0.1)
            before = set(self.app_pids())
            # -g hands over the file without bringing the app to the front.
            background = ["-g"] if os.environ.get("OSCI_AUTOMATION_FOREGROUND") != "1" else []
            subprocess.run(["open", *background, "-a", str(self.app_path), str(path)], check=True)
            # A stray copy started anyway is stopped; the file reached no session.
            time.sleep(0.3)
            for pid in set(self.app_pids()) - before - {self.app_pid}:
                self.terminate_pid(pid)
        else:
            subprocess.run(self.cli("drop-files", "--file", str(path), "--class", editor_class, "--exact"), check=True)

    def projucer_path(self) -> Path:
        if os.environ.get("PROJUCER"):
            return Path(os.environ["PROJUCER"]).expanduser()
        if is_macos():
            return Path.home() / "JUCE" / "Projucer.app" / "Contents" / "MacOS" / "Projucer"
        if is_windows():
            return Path("C:/JUCE/Projucer.exe")
        return Path.home() / "JUCE" / "Projucer"

    def find_msbuild(self) -> str:
        if os.environ.get("MSBUILD"):
            return os.environ["MSBUILD"]

        for name in ["MSBuild.exe", "MSBuild"]:
            path = shutil.which(name)
            if path:
                return path

        vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
        if vswhere.exists():
            completed = subprocess.run([
                str(vswhere),
                "-latest",
                "-requires",
                "Microsoft.Component.MSBuild",
                "-find",
                r"MSBuild\**\Bin\MSBuild.exe",
            ], text=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            for line in completed.stdout.splitlines():
                if line.strip():
                    return line.strip()

        return "MSBuild"

    def build_app(self) -> None:
        projucer = self.projucer_path()
        if not projucer.exists():
            self.die(f"Projucer not found: {projucer}. Set PROJUCER to override.")

        product = self.app_name
        if product not in {"osci-render", "osci-motion", "sosci"}:
            self.die(f"Automatic build is not configured for {product}; supply an already built app.")
        self.log(f"Resaving {product}.jucer")
        subprocess.check_call([str(projucer), "--resave", f"{product}.jucer"], cwd=self.root_dir)
        self.log(f"Building {product} Debug standalone")

        if is_macos():
            subprocess.check_call([
                "xcodebuild",
                "-project",
                f"{product}.xcodeproj",
                "-scheme",
                f"{product} - Standalone Plugin",
                "-configuration",
                "Debug",
                "-arch",
                platform.machine(),
                "build",
            ], cwd=self.root_dir / "Builds" / product / "MacOSX")
        elif is_windows():
            subprocess.check_call([
                self.find_msbuild(),
                str(self.root_dir / "Builds" / product / "VisualStudio2022" / f"{product}.sln"),
                "/p:Configuration=Debug",
                "/p:Platform=x64",
                "/m",
            ], cwd=self.root_dir)
        elif is_linux():
            subprocess.check_call([
                "make",
                "-C",
                str(self.root_dir / "Builds" / product / "LinuxMakefile"),
                "CONFIG=Debug",
                "Standalone",
                f"-j{os.cpu_count() or 4}",
            ], cwd=self.root_dir)
        else:
            self.die(f"Unsupported platform for --build-app: {platform.system()}")

    def prepare_profile(self, launch_home: Path) -> dict:
        command = self.jw(
            "prepare-juce-profile",
            "--home",
            launch_home,
            "--app-name",
            self.app_name,
            "--source-home",
            self.source_home,
            "--copy-setting",
            "osci-licensing.settings",
            "--keep-audio-state",
        )

        completed = subprocess.run([str(part) for part in command], cwd=self.root_dir, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if completed.returncode != 0:
            self.die(f"Could not prepare jucewright profile:\n{completed.stdout}")

        try:
            profile = json.loads(completed.stdout)
        except json.JSONDecodeError:
            self.die(f"Could not parse jucewright profile output:\n{completed.stdout}")

        settings_file = profile.get("settingsFile")
        if not settings_file:
            self.die("Jucewright profile output did not include a settingsFile; refusing to launch without disabling audio input.")

        audio_output = self.disable_profile_audio_input(Path(settings_file), self.audio_output)
        profile["disabledAudioInput"] = True
        profile["audioOutputDeviceName"] = audio_output
        if not audio_output:
            self.die("Prepared jucewright profile has no audio output device. Configure the standalone output device once, then rerun the browser automation.")

        profile["ffmpegFile"] = self.copy_profile_ffmpeg(profile, launch_home)
        self.reset_profile_layout(profile, launch_home)
        if self.legal_only:
            # Reset acknowledgements, preserving the installer's offline document cache.
            legal_file = Path(profile['supportDirectory']) / 'osci-licensing.settings'
            if not legal_file.resolve().is_relative_to(launch_home.resolve()):
                self.die('Legal smoke profile must be isolated')
            if legal_file.exists():
                tree = ET.parse(legal_file)
                root = tree.getroot()
                for entry in list(root):
                    name = entry.get('name', '')
                    if name.startswith('legal.') and not name.startswith('legal.cache.'):
                        root.remove(entry)
                tree.write(legal_file, encoding='utf-8', xml_declaration=True)

        return profile

    def copy_profile_ffmpeg(self, profile: dict, launch_home: Path) -> str | None:
        support_directory_value = profile.get("supportDirectory")
        if not support_directory_value:
            return None

        support_directory = Path(support_directory_value)
        try:
            relative_support_directory = support_directory.relative_to(launch_home)
        except ValueError:
            return None

        executable_name = "ffmpeg.exe" if is_windows() else "ffmpeg"
        source = self.source_home / relative_support_directory / "osci-render" / executable_name
        if not source.is_file():
            return None

        destination = support_directory / "osci-render" / executable_name
        destination.parent.mkdir(parents=True, exist_ok=True)
        # On a Mac the copy shares the original's space on disk.
        if sys.platform != "darwin" or subprocess.run(["cp", "-c", str(source), str(destination)], capture_output=True).returncode != 0:
            shutil.copy2(source, destination)
        return str(destination)

    @staticmethod
    def reset_profile_layout(profile: dict, launch_home: Path) -> None:
        """Start from the default workspace layout (any product's `<product>.layout.*`
        settings), whatever the user last arranged."""
        support = Path(profile.get("supportDirectory", ""))
        if not support.is_dir() or not support.resolve().is_relative_to(launch_home.resolve()):
            return
        for settings in support.glob("*_globals.settings"):
            tree = ET.parse(settings)
            root = tree.getroot()
            layout = [entry for entry in root if ".layout." in entry.get("name", "")]
            for entry in layout:
                root.remove(entry)
            if layout:
                tree.write(settings, xml_declaration=True, encoding="UTF-8")

    @staticmethod
    def disable_profile_audio_input(settings_file: Path, audio_output_override: str | None = None) -> str | None:
        if settings_file.exists():
            tree = ET.parse(settings_file)
            root = tree.getroot()
        else:
            root = ET.Element("PROPERTIES")
            tree = ET.ElementTree(root)

        audio_value = None
        for child in root.findall("VALUE"):
            if child.get("name") == "audioSetup":
                audio_value = child
                break

        if audio_value is None:
            audio_value = ET.SubElement(root, "VALUE", {"name": "audioSetup"})

        setup = audio_value.find("DEVICESETUP")
        if setup is None:
            setup = ET.SubElement(audio_value, "DEVICESETUP")

        setup.set("audioInputDeviceName", "")
        setup.set("audioDeviceInChans", "0")
        setup.attrib.pop("audioDeviceOutChans", None)
        if audio_output_override is not None:
            setup.set("audioOutputDeviceName", audio_output_override)
        audio_output = setup.get("audioOutputDeviceName")

        for midi_input in list(setup.findall("MIDIINPUT")):
            setup.remove(midi_input)

        for child in root.findall("VALUE"):
            if child.get("name") == "shouldMuteInput":
                child.set("val", "1")
                break
        else:
            ET.SubElement(root, "VALUE", {"name": "shouldMuteInput", "val": "1"})

        tree.write(settings_file, encoding="UTF-8", xml_declaration=True)
        return audio_output

    def start_audio_permission_prompt_watcher(self) -> subprocess.Popen | None:
        if not is_macos():
            return None

        script = r'''
set endDate to (current date) + 120
repeat while (current date) < endDate
    tell application "System Events"
        try
            repeat with processName in {"UserNotificationCenter", "CoreServicesUIAgent", "osci-render"}
                if exists process (processName as text) then
                    tell process (processName as text)
                        repeat with appWindow in windows
                            set combinedText to ""
                            try
                                set combinedText to (value of static texts of appWindow) as text
                            end try
                            try
                                set combinedText to combinedText & " " & (name of appWindow)
                            end try

                            if my isAudioPermissionPrompt(combinedText) then
                                if my clickDenyButton(appWindow) then
                                    return
                                end if
                            end if
                        end repeat
                    end tell
                end if
            end repeat
        end try
    end tell

    delay 0.2
end repeat

on isAudioPermissionPrompt(promptText)
    return promptText contains "Microphone" or promptText contains "microphone" or promptText contains "record your system audio" or promptText contains "capture audio from other applications"
end isAudioPermissionPrompt

on clickDenyButton(appWindow)
    tell application "System Events"
        try
            click button "Don’t Allow" of appWindow
            return true
        end try

        try
            click button "Don't Allow" of appWindow
            return true
        end try

        try
            click button 2 of appWindow
            return true
        end try
    end tell

    return false
end clickDenyButton
'''

        return subprocess.Popen(["osascript", "-e", script], cwd=self.root_dir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def session_pids(self) -> list[int]:
        if self.jucewright is None or not is_executable(self.jucewright):
            return []

        completed = subprocess.run(self.jw("list"), cwd=self.root_dir, text=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        if completed.returncode != 0:
            return []

        pids: list[int] = []
        pattern = re.compile(r"^(\S+)\s+pid=(\d+)")
        for line in completed.stdout.splitlines():
            match = pattern.search(line)
            if match and match.group(1) == self.session:
                pids.append(int(match.group(2)))
        return pids

    def app_pids(self) -> list[int]:
        """Every running process of the app bundle under test (macOS)."""
        completed = subprocess.run(["pgrep", "-f", str(Path(self.app_path)) + "/Contents/MacOS/"], text=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        return [int(pid) for pid in completed.stdout.split() if pid.isdigit()]

    def terminate_pid(self, pid: int) -> None:
        if is_windows():
            subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            return

        try:
            os.kill(pid, signal.SIGTERM)
        except ProcessLookupError:
            return
        except PermissionError:
            return

        deadline = time.time() + 2.0
        while time.time() < deadline:
            if not process_exists(pid):
                return
            time.sleep(0.1)

        try:
            os.kill(pid, signal.SIGKILL)
        except OSError:
            pass

    def stop_app(self) -> None:
        if self.keep_app:
            return

        pids = []
        if self.app_pid is not None:
            pids.append(self.app_pid)
        pids.extend(pid for pid in self.session_pids() if pid not in pids)

        for pid in pids:
            self.terminate_pid(pid)

        self.app_pid = None

    def launch_app(self, label: str, env: dict | None = None) -> None:
        self.stop_app()
        time.sleep(0.5)

        self.launch_index += 1
        suffix = f"{self.launch_index:02d}_{slug(label)}"
        launch_home = self.automation_home_root / suffix
        launch_home.mkdir(parents=True, exist_ok=True)
        stdout_log = self.artifact_dir / f"osci-render.{suffix}.stdout.log"
        stderr_log = self.artifact_dir / f"osci-render.{suffix}.stderr.log"
        launch_log = self.artifact_dir / f"launch.{suffix}.json"
        profile = self.prepare_profile(launch_home)
        if not profile.get("disabledAudioInput"):
            self.die("Internal error: refusing to launch before disabling profile audio input.")

        self.log(f"Launching {self.app_name} ({label})")
        command = self.jw(
            "launch",
            "--app",
            self.app_path,
            "--app-name",
            self.app_name,
            "--session",
            self.session,
            "--artifact-dir",
            self.artifact_dir,
            "--home",
            launch_home,
            "--no-profile",
            "--stdout",
            stdout_log,
            "--stderr",
            stderr_log,
            "--timeout-ms",
            self.session_timeout_seconds * 1000,
        )
        # The app opens behind whatever the user is working in (automation
        # treats it as frontmost); OSCI_AUTOMATION_FOREGROUND=1 brings it forward.
        if sys.platform == "darwin" and os.environ.get("OSCI_AUTOMATION_FOREGROUND") != "1":
            command.append("--background")
        for name, value in (env or {}).items():
            command += ["--env", f"{name}={value}"]

        prompt_watcher = self.start_audio_permission_prompt_watcher()
        try:
            completed = subprocess.run([str(part) for part in command], cwd=self.root_dir, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        finally:
            if prompt_watcher is not None and prompt_watcher.poll() is None:
                prompt_watcher.terminate()

        if completed.returncode != 0:
            launch_log.write_text(completed.stdout, encoding="utf-8")
            self.die(f"Timed out waiting for jucewright session '{self.session}' (see {launch_log}, {stderr_log})")

        try:
            payload = json.loads(completed.stdout)
            payload["profile"] = profile
            launch_log.write_text(json.dumps(payload), encoding="utf-8")
            matched = payload.get("matchedSession", {})
            pid = matched.get("pid")
            self.app_pid = int(pid) if pid is not None else None
        except Exception:
            launch_log.write_text(completed.stdout, encoding="utf-8")
            self.app_pid = None

        time.sleep(0.9)
        if not self.legal_only and not self.installer_legal_only:
            self.acknowledge_startup_legal()

    def acknowledge_startup_legal(self) -> None:
        # A copied profile may not have acknowledged this build's documents:
        # agree in the isolated automation profile, with statistics off.
        agree = "I agree to the terms and acknowledge the privacy policy"
        for _ in range(8):
            snapshot = subprocess.run([str(part) for part in self.cli("snapshot", "--json", "--full")], cwd=self.root_dir, text=True, capture_output=True).stdout
            if agree in snapshot:
                break
            time.sleep(0.5)
        else:
            return
        self.log("Agreeing to Privacy & Terms in the isolated profile")
        for args in (("set-checked", "--name", "Share anonymous version and platform statistics", "--exact", "false"),
                     ("set-checked", "--name", agree, "--exact", "true"),
                     ("click", "--name", "Continue", "--exact")):
            completed = subprocess.run([str(part) for part in self.cli(*args)], cwd=self.root_dir, text=True, capture_output=True)
            # Statistics are optional; agreeing and continuing are not.
            if completed.returncode != 0 and "statistics" not in args[2]:
                self.die("Could not agree to Privacy & Terms: " + completed.stdout[-400:])
        time.sleep(0.5)

    def mcp_call(self, label: str, request: dict) -> bool:
        payload = json.dumps(request)
        return self.step_action(label, lambda: self.call(self.jw("mcp"), stdin=payload + "\n"), True, "mcp", ".json")

    def native_escape(self) -> None:
        if is_macos():
            self.call(["osascript", "-e", 'tell application "System Events" to key code 53'])
            return
        if is_windows():
            powershell = shutil.which("powershell") or shutil.which("pwsh")
            if powershell:
                self.call([powershell, "-NoProfile", "-Command", "$w=New-Object -ComObject WScript.Shell; $w.SendKeys('{ESC}')"])
                return
        if is_linux():
            xdotool = shutil.which("xdotool")
            if xdotool:
                self.call([xdotool, "key", "Escape"])
                return
