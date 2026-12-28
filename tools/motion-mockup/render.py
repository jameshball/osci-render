#!/usr/bin/env python3
"""Renders osci-motion mockups with headless Chrome.

  render.py shot PAGE OUT.png [--size 1440x900] [--scale 2] [--query "scenario=x&t=120"] [--crop x,y,w,h]
  render.py frames PAGE OUT.png --scenario NAME --times 0,40,80 [--crop x,y,w,h] [--zoom 2]
      a strip of frames, each labelled with its time, for checking an animation
  render.py compare A.png B.png OUT.png [--labels "app,mockup"] [--crop x,y,w,h]
      two pictures side by side and their difference, for calibrating a mockup
      against the app (crop in the pictures' own pixels)

PAGE is an .html file. Crops are in CSS pixels (the page's), scaled with it.
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path
from urllib.parse import quote

from PIL import Image, ImageChops, ImageDraw, ImageFont

CHROME_CANDIDATES = [
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
    "/Applications/Chromium.app/Contents/MacOS/Chromium",
    "C:/Program Files/Google/Chrome/Application/chrome.exe",
    "/usr/bin/google-chrome",
    "/usr/bin/chromium",
]
HERE = Path(__file__).resolve().parent
LABEL_FONT = HERE.parents[1] / "Resources/fonts/FiraSans-Regular.ttf"


def chrome():
    for candidate in CHROME_CANDIDATES:
        if Path(candidate).exists():
            return candidate
    sys.exit("No Chrome or Chromium found")


def size(text):
    width, height = text.lower().split("x")
    return int(width), int(height)


def box(text, scale):
    return tuple(round(float(v) * scale) for v in text.split(",")) if text else None


def shoot(page, out, width, height, scale, query=""):
    url = Path(page).resolve().as_uri() + ("?" + query if query else "")
    with tempfile.TemporaryDirectory() as profile:
        subprocess.run([chrome(), "--headless=new", "--disable-gpu", "--hide-scrollbars", "--allow-file-access-from-files",
                        f"--user-data-dir={profile}", "--no-first-run", "--disable-extensions", "--mute-audio",
                        f"--force-device-scale-factor={scale}", f"--window-size={width},{height}",
                        "--virtual-time-budget=3000", f"--screenshot={Path(out).resolve()}", url],
                       check=True, capture_output=True)


def crop(path, rect):
    if rect is None:
        return Image.open(path).convert("RGB")
    x, y, w, h = rect
    return Image.open(path).convert("RGB").crop((x, y, x + w, y + h))


def font(px):
    return ImageFont.truetype(str(LABEL_FONT), px)


def labelled(images, labels, gap=16, pad=12):
    label_height = 28
    width = sum(i.width for i in images) + gap * (len(images) - 1) + pad * 2
    height = max(i.height for i in images) + label_height + pad * 2
    sheet = Image.new("RGB", (width, height), (36, 37, 40))
    draw = ImageDraw.Draw(sheet)
    x = pad
    for image, label in zip(images, labels):
        draw.text((x, pad), label, fill=(230, 230, 225), font=font(18))
        sheet.paste(image, (x, pad + label_height))
        x += image.width + gap
    return sheet


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    shot = sub.add_parser("shot")
    shot.add_argument("page")
    shot.add_argument("out")
    frames = sub.add_parser("frames")
    frames.add_argument("page")
    frames.add_argument("out")
    frames.add_argument("--scenario", required=True)
    frames.add_argument("--times", required=True)
    frames.add_argument("--zoom", type=int, default=1, help="enlarge each frame this many times, nearest neighbour, for pixel peeping")
    for command in (shot, frames):
        command.add_argument("--size", default="1440x900")
        command.add_argument("--scale", type=float, default=2)
        command.add_argument("--query", default="")
        command.add_argument("--crop")
    compare = sub.add_parser("compare")
    compare.add_argument("a")
    compare.add_argument("b")
    compare.add_argument("out")
    compare.add_argument("--labels", default="A,B")
    compare.add_argument("--crop")
    args = parser.parse_args()

    if args.command == "compare":
        rect = box(args.crop, 1)
        a, b = crop(args.a, rect), crop(args.b, rect)
        b = b.resize(a.size)
        difference = ImageChops.difference(a, b).point(lambda v: min(255, v * 4))
        labelled([a, b, difference], args.labels.split(",") + ["difference ×4"]).save(args.out)
        return

    width, height = size(args.size)
    rect = box(args.crop, args.scale)
    if args.command == "shot":
        with tempfile.TemporaryDirectory() as temp:
            raw = Path(temp) / "raw.png"
            shoot(args.page, raw, width, height, args.scale, args.query)
            crop(raw, rect).save(args.out)
        return

    times = [t.strip() for t in args.times.split(",")]
    images = []
    with tempfile.TemporaryDirectory() as temp:
        for t in times:
            raw = Path(temp) / f"{t}.png"
            query = "&".join(part for part in [args.query, f"scenario={quote(args.scenario)}", f"t={t}"] if part)
            shoot(args.page, raw, width, height, args.scale, query)
            image = crop(raw, rect)
            if args.zoom > 1:
                image = image.resize((image.width * args.zoom, image.height * args.zoom), Image.NEAREST)
            images.append(image)
    labelled(images, [f"{t} ms" for t in times]).save(args.out)


if __name__ == "__main__":
    main()
