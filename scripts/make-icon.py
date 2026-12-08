"""Builds the launcher icon: one .ico with every size Windows asks for.

The previous icon had a single 32x32 frame, so the 48 px desktop/taskbar and
256 px explorer views upscaled it and it looked soft. This source is the
1240x1240 NetEase logo shipped in the MSIX package; every frame is resampled
from it with LANCZOS and written as a PNG-compressed ICO entry.

Usage: python scripts/make-icon.py
Produces src/launcher/ncm.ico (tracked) and build/launcher-test/ncm.ico.
"""

import os
import struct

from PIL import Image

SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PKG = r"C:\Program Files\WindowsApps\1F8B0F94.122165AE053F_3.1.23.0_x64__j2p0p5q0044a6"
SOURCE_CANDIDATES = [
    os.path.join(PKG, "Assets", "Square310x310Logo.scale-400.png"),
    os.path.join(REPO, "src", "launcher", "ncm-source.png"),
]


def load_source():
    for path in SOURCE_CANDIDATES:
        if os.path.exists(path):
            image = Image.open(path).convert("RGBA")
            print("source:", path, image.size)
            return image
    raise SystemExit("no source image found")


def square(image):
    """Centre-crop to a square so the logo is not squashed."""
    width, height = image.size
    if width == height:
        return image
    side = min(width, height)
    left = (width - side) // 2
    top = (height - side) // 2
    return image.crop((left, top, left + side, top + side))


def trim(image):
    """Drop the transparent margin the store logo is padded with.

    Square310x310Logo.scale-400.png is 1240x1240 but the artwork only covers
    620x620 of it (25% clear on every side), so an untrimmed icon draws at half
    the size of a normal desktop icon.
    """
    box = image.getbbox()
    if not box:
        return image
    trimmed = image.crop(box)
    print("trimmed:", image.size, "->", trimmed.size)
    return trimmed


def write_ico(image, path, sizes):
    frames = []
    for size in sizes:
        frame = image.resize((size, size), Image.Resampling.LANCZOS)
        frames.append((size, frame))

    header = struct.pack("<HHH", 0, 1, len(frames))
    entries = b""
    payload = b""
    offset = len(header) + 16 * len(frames)
    for size, frame in frames:
        import io

        buffer = io.BytesIO()
        frame.save(buffer, format="PNG", optimize=True)
        data = buffer.getvalue()
        # 256 is stored as 0 in the directory entry.
        dimension = 0 if size >= 256 else size
        entries += struct.pack(
            "<BBBBHHII", dimension, dimension, 0, 0, 1, 32, len(data), offset
        )
        payload += data
        offset += len(data)

    with open(path, "wb") as handle:
        handle.write(header + entries + payload)
    print("wrote:", path, os.path.getsize(path), "bytes,", len(frames), "frames")


def main():
    image = trim(square(load_source()))
    targets = [
        os.path.join(REPO, "src", "launcher", "ncm.ico"),
        os.path.join(REPO, "build", "launcher-test", "ncm.ico"),
    ]
    for target in targets:
        os.makedirs(os.path.dirname(target), exist_ok=True)
        write_ico(image, target, SIZES)


if __name__ == "__main__":
    main()
