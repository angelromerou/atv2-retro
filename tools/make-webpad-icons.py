#!/usr/bin/env python3
"""Rebuild the two Web Gamepad home-screen icons with Pillow."""

from pathlib import Path

from PIL import Image, ImageDraw


root = Path(__file__).resolve().parents[1]
size = 512
icon = Image.new("RGB", (size, size))
draw = ImageDraw.Draw(icon)
for y in range(size):
    weight = 1 - y / (size - 1)
    draw.line((0, y, size, y), fill=(int(13 + 19 * weight), int(19 + 27 * weight), int(34 + 36 * weight)))

draw.rounded_rectangle((94, 183, 418, 343), radius=75, fill="#0b101e")
draw.rounded_rectangle((94, 172, 418, 323), radius=72, fill="#25364e", outline="#647b99", width=5)
draw.rounded_rectangle((138, 235, 208, 253), radius=7, fill="#f3f6fe")
draw.rounded_rectangle((164, 209, 182, 279), radius=7, fill="#f3f6fe")
for x, y, color in ((340, 221, "#9af0cd"), (317, 244, "#dab7fe"), (363, 244, "#ff9fa4"), (340, 267, "#9ec9ff")):
    draw.ellipse((x - 9, y - 9, x + 9, y + 9), fill=color)
for x in (234, 278):
    draw.ellipse((x - 12, 274, x + 12, 298), fill="#526686", outline="#8295ad", width=2)

for pixels in (192, 512):
    icon.resize((pixels, pixels), Image.Resampling.LANCZOS).save(root / "atvroms" / f"gamepad-icon-{pixels}.png")
