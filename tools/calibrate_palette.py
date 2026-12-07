# SPDX-License-Identifier: GPL-3.0-or-later
#
# Copyright (C) 2026 Evan Pelletier
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

import argparse
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageOps

from palette_config import DEFAULT_PALETTE_PATH, save_palette_config

try:
    import pillow_heif

    pillow_heif.register_heif_opener()
except ImportError:
    pass

# Expected order of the 6 color bands matching ink_convert.py
COLOR_LABELS = [
    ("Black", 0x0),
    ("White", 0x1),
    ("Yellow", 0x2),
    ("Red", 0x3),
    ("Blue", 0x5),
    ("Green", 0x6),
]

# Pure RGB values matching inky_e673's 6-color palette indices 0..5
PURE_PALETTE_RGB = [
    (0, 0, 0),
    (255, 255, 255),
    (255, 255, 0),
    (255, 0, 0),
    (0, 0, 255),
    (0, 255, 0),
]


def build_calibration_image(
    width: int = 800,
    height: int = 480,
    orientation: str = "vertical",
) -> Image.Image:
    """
    Build a 6-band calibration image (1/6th per Spectra 6 color, zero dithering)
    in 'P' mode with indices 0..5 (Black, White, Yellow, Red, Blue, Green).
    """
    if orientation not in ("vertical", "horizontal"):
        raise ValueError("orientation must be 'vertical' or 'horizontal'")

    img = Image.new("P", (width, height))
    flat_palette = [c for rgb in PURE_PALETTE_RGB for c in rgb]
    img.putpalette(flat_palette)

    num_bands = len(COLOR_LABELS)
    for i in range(num_bands):
        if orientation == "vertical":
            x0 = int(round(i * width / num_bands))
            x1 = int(round((i + 1) * width / num_bands))
            img.paste(i, (x0, 0, x1, height))
        else:
            y0 = int(round(i * height / num_bands))
            y1 = int(round((i + 1) * height / num_bands))
            img.paste(i, (0, y0, width, y1))

    return img


def display_calibration_pattern(orientation: str = "vertical") -> None:
    """Display the 6-band calibration pattern on a connected Pimoroni Inky display."""
    try:
        from inky.auto import auto
    except ImportError as exc:
        raise RuntimeError(
            "The 'inky' library is required for --display (install on Raspberry Pi via "
            "pip install -r tools/requirements.txt)."
        ) from exc

    display = auto()
    img = build_calibration_image(display.width, display.height, orientation=orientation)
    display.set_image(img)
    display.show()


def extract_palette(
    image: Image.Image,
    orientation: str = "vertical",
    blur_radius: float = 8.0,
    margin: float = 0.15,
) -> tuple[list[tuple[int, int, int]], list[tuple[int, int, int, int]]]:
    """
    Blur a photo of a 6-band calibration screen (1/6th per color) and extract
    the median RGB color from the inner region of each band.

    Returns (palette_rgb, sample_boxes) where sample_boxes are (x0, y0, x1, y1).
    """
    if orientation not in ("vertical", "horizontal"):
        raise ValueError("orientation must be 'vertical' or 'horizontal'")
    if not (0.0 <= margin < 0.5):
        raise ValueError("margin must be in [0.0, 0.5)")

    rgb = ImageOps.exif_transpose(image).convert("RGB")
    if blur_radius > 0:
        rgb = rgb.filter(ImageFilter.GaussianBlur(radius=blur_radius))

    arr = np.asarray(rgb, dtype=np.uint8)
    h, w, _ = arr.shape
    num_bands = len(COLOR_LABELS)

    palette: list[tuple[int, int, int]] = []
    boxes: list[tuple[int, int, int, int]] = []

    for i in range(num_bands):
        if orientation == "vertical":
            bx0 = int(round(i * w / num_bands))
            bx1 = int(round((i + 1) * w / num_bands))
            by0, by1 = 0, h
        else:
            bx0, bx1 = 0, w
            by0 = int(round(i * h / num_bands))
            by1 = int(round((i + 1) * h / num_bands))

        dx = int((bx1 - bx0) * margin)
        dy = int((by1 - by0) * margin)
        sx0, sx1 = bx0 + dx, max(bx0 + dx + 1, bx1 - dx)
        sy0, sy1 = by0 + dy, max(by0 + dy + 1, by1 - dy)

        patch = arr[sy0:sy1, sx0:sx1]
        med = np.median(patch.reshape(-1, 3), axis=0)
        color = (int(round(med[0])), int(round(med[1])), int(round(med[2])))
        palette.append(color)
        boxes.append((sx0, sy0, sx1, sy1))

    return palette, boxes


def format_palette_snippet(palette: list[tuple[int, int, int]]) -> str:
    """Format extracted RGB tuples as a paste-ready DESATURATED_PALETTE block."""
    lines = ["DESATURATED_PALETTE = ["]
    for idx, ((name, nibble), (r, g, b)) in enumerate(zip(COLOR_LABELS, palette)):
        rgb_str = f"({r}, {g}, {b}),"
        lines.append(f"    {rgb_str:<17} # {idx}: {name:<6} (0x{nibble:x})")
    lines.append("]")
    return "\n".join(lines)


def save_debug_image(
    image: Image.Image,
    palette: list[tuple[int, int, int]],
    boxes: list[tuple[int, int, int, int]],
    output_path: Path,
) -> None:
    """Save an annotated copy showing each sampled region and extracted swatch."""
    vis = ImageOps.exif_transpose(image).convert("RGB")
    draw = ImageDraw.Draw(vis)
    for (name, _), (r, g, b), (x0, y0, x1, y1) in zip(COLOR_LABELS, palette, boxes):
        draw.rectangle([x0, y0, x1 - 1, y1 - 1], outline=(255, 0, 255), width=3)
        sw = min(40, max(12, (x1 - x0) // 3))
        sh = min(40, max(12, (y1 - y0) // 3))
        draw.rectangle([x0 + 4, y0 + 4, x0 + 4 + sw, y0 + 4 + sh], fill=(r, g, b), outline=(255, 255, 255))
        draw.text((x0 + 8, y0 + 8 + sh), f"{name}\n({r},{g},{b})", fill=(255, 0, 255))
    vis.save(output_path)


def main() -> None:
    parser = argparse.ArgumentParser(
        description=(
            "Extract calibrated Spectra 6 RGB values from a photo of a 6-band "
            "display (Black, White, Yellow, Red, Blue, Green)."
        )
    )
    mode_group = parser.add_mutually_exclusive_group(required=True)
    mode_group.add_argument(
        "-f",
        "--file",
        type=Path,
        help="Path to the cropped photo of the 6-color display.",
    )
    mode_group.add_argument(
        "--display",
        action="store_true",
        help="Put a connected Pimoroni Inky display into calibration mode (show 6 color bands).",
    )
    parser.add_argument(
        "--orientation",
        choices=("vertical", "horizontal"),
        default="vertical",
        help="Direction of the 6 equal color bands (default: vertical, left-to-right).",
    )
    parser.add_argument(
        "--blur",
        type=float,
        default=8.0,
        help="Gaussian blur radius applied before sampling (default: 8.0).",
    )
    parser.add_argument(
        "--margin",
        type=float,
        default=0.15,
        help="Inner margin fraction ignored on each side of a band (default: 0.15).",
    )
    parser.add_argument(
        "--debug",
        type=Path,
        help="Optional output path for an annotated image showing sampled boxes.",
    )
    parser.add_argument(
        "--config",
        type=Path,
        default=DEFAULT_PALETTE_PATH,
        help=f"Output palette YAML config path (default: {DEFAULT_PALETTE_PATH}).",
    )

    args = parser.parse_args()

    if args.display:
        display_calibration_pattern(orientation=args.orientation)
        print("Calibration pattern displayed (Black, White, Yellow, Red, Blue, Green).")
        return

    with Image.open(args.file) as img:
        palette, boxes = extract_palette(
            img,
            orientation=args.orientation,
            blur_radius=args.blur,
            margin=args.margin,
        )
        save_palette_config(palette, args.config)
        print(f"Saved calibrated palette to: {args.config}\n")
        print(format_palette_snippet(palette))
        if args.debug:
            save_debug_image(img, palette, boxes, args.debug)
            print(f"\nSaved debug image: {args.debug}")


if __name__ == "__main__":
    main()
