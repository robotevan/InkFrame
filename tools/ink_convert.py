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
from typing import Optional

import numpy as np
from PIL import Image, ImageEnhance, ImageFilter, ImageOps

from palette_config import (
    DEFAULT_DESATURATED_PALETTE,
    DEFAULT_PALETTE_PATH,
    load_palette_config,
)

try:
    import pillow_heif

    pillow_heif.register_heif_opener()
except ImportError:
    pass

# constants for files
FILE_BASE_NAME = "image_"
FILE_EXTENSION = ".ink"
SUPPORTED_EXTS = {".jpg", ".jpeg", ".png", ".webp", ".bmp", ".tif", ".tiff", ".heic", ".heif"}

# constants for EINK (Spectra 6: 800x480, 6 colors)
FRAME_RESOLUTION = (800, 480)
PORTRAIT_RESOLUTION = (480, 800)
# Calibrated physical frame cutout window (5 3/8" x 3 3/8" + 1/8" bleed @ 127 PPI, shifted down 1/8")
FRAMED_WINDOW_SIZE = (699, 445)
FRAMED_OFFSET_X = 0
FRAMED_OFFSET_Y = 16
ORIENTATION_LANDSCAPE = "landscape"
ORIENTATION_PORTRAIT = "portrait"
FRAME_COLOURS = 6
PALETTE_TO_NIBBLE = (0x0, 0x1, 0x2, 0x3, 0x5, 0x6)

# Spectra 6 palettes in index order 0..5 -> hardware nibbles [0x0, 0x1, 0x2, 0x3, 0x5, 0x6]
SATURATED_PALETTE = [
    (0, 0, 0),        # 0: Black  (0x0)
    (255, 255, 255),  # 1: White  (0x1)
    (255, 255, 0),    # 2: Yellow (0x2)
    (255, 0, 0),      # 3: Red    (0x3)
    (0, 0, 255),      # 4: Blue   (0x5)
    (0, 255, 0),      # 5: Green  (0x6)
]

DESATURATED_PALETTE = DEFAULT_DESATURATED_PALETTE


def detect_orientation(image: Image.Image) -> str:
    """
    Determine whether an EXIF-normalized image is portrait or landscape.
    """
    transposed = ImageOps.exif_transpose(image)
    return ORIENTATION_PORTRAIT if transposed.height > transposed.width else ORIENTATION_LANDSCAPE


def resize_image(
    image: Image.Image,
    orientation: str = ORIENTATION_LANDSCAPE,
    target_size: Optional[tuple[int, int]] = None,
) -> Image.Image:
    """
    Auto-orient via EXIF and center-crop/resize to 800x480 (landscape), 480x800 (portrait),
    or a custom `(width, height)` window size.
    """
    if orientation not in (ORIENTATION_LANDSCAPE, ORIENTATION_PORTRAIT):
        raise ValueError(f"Unsupported orientation: {orientation}")

    if target_size is None:
        target_size = PORTRAIT_RESOLUTION if orientation == ORIENTATION_PORTRAIT else FRAME_RESOLUTION
    image = ImageOps.exif_transpose(image).convert("RGB")
    return ImageOps.fit(image, target_size, Image.Resampling.LANCZOS)


def place_in_frame_window(
    panel_image: Image.Image,
    offset_x: int = FRAMED_OFFSET_X,
    offset_y: int = FRAMED_OFFSET_Y,
    border: str = "white",
) -> Image.Image:
    """
    Place a dithered ("P" mode) panel-oriented image onto a full 800x480 canvas
    centered and shifted by `(offset_x, offset_y)`, padded with white or black.
    """
    if panel_image.mode != "P":
        raise ValueError("Image must be in 'P' mode with palette indices.")
    if border == "white":
        bg_idx = 1
    elif border == "black":
        bg_idx = 0
    else:
        raise ValueError(f"Unsupported border color: {border}")

    canvas_w, canvas_h = FRAME_RESOLUTION
    img_w, img_h = panel_image.size
    left = (canvas_w - img_w) // 2 + offset_x
    top = (canvas_h - img_h) // 2 + offset_y

    canvas = Image.new("P", (canvas_w, canvas_h), color=bg_idx)
    palette = panel_image.getpalette()
    if palette:
        canvas.putpalette(palette)
    canvas.paste(panel_image, (left, top))
    return canvas


def rotate_for_panel(image: Image.Image, portrait_rotate: str = "cw") -> Image.Image:
    """
    Rotate a 480x800 portrait image 90 degrees into the panel's native 800x480 layout.
    """
    if portrait_rotate == "cw":
        return image.transpose(Image.Transpose.ROTATE_270)
    if portrait_rotate == "ccw":
        return image.transpose(Image.Transpose.ROTATE_90)
    raise ValueError(f"Unsupported portrait_rotate direction: {portrait_rotate}")


def sharpen_image(image: Image.Image) -> Image.Image:
    """
    Apply a subtle unsharp mask to restore edge crispness after downscaling.
    """
    return image.filter(ImageFilter.UnsharpMask(radius=1, percent=80, threshold=3))


def _box_sum(arr: np.ndarray, k: int) -> np.ndarray:
    """Compute k x k sliding-window sums over axes (0, 1) using a summed-area table."""
    pad_width = ((1, 0), (1, 0)) + ((0, 0),) * (arr.ndim - 2)
    sat = np.pad(arr, pad_width, mode="constant").cumsum(axis=0).cumsum(axis=1)
    return sat[k:, k:] - sat[:-k, k:] - sat[k:, :-k] + sat[:-k, :-k]


def apply_painted_effect(
    image: Image.Image,
    radius: int = 1,
    strength: float = 0.35,
) -> Image.Image:
    """
    Apply a Kuwahara oil-painting filter blended with the original image to soften
    micro-texture into subtle brushstroke-like regions while preserving sharp edges.
    """
    rgb = image.convert("RGB")
    s = max(0.0, min(1.0, strength))
    if radius <= 0 or s == 0.0:
        return rgb

    arr = np.asarray(rgb, dtype=np.float64)
    h, w, _ = arr.shape
    k = radius + 1
    area = float(k * k)

    padded = np.pad(arr, ((radius, radius), (radius, radius), (0, 0)), mode="edge")
    lum = 0.299 * padded[..., 0] + 0.587 * padded[..., 1] + 0.114 * padded[..., 2]

    mean_rgb = _box_sum(padded, k) / area
    mean_lum = _box_sum(lum, k) / area
    var_lum = _box_sum(lum * lum, k) / area - mean_lum * mean_lum

    quad_slices = (
        (slice(0, h), slice(0, w)),
        (slice(0, h), slice(radius, radius + w)),
        (slice(radius, radius + h), slice(0, w)),
        (slice(radius, radius + h), slice(radius, radius + w)),
    )

    quad_vars = np.stack([var_lum[ys, xs] for ys, xs in quad_slices], axis=0)
    quad_means = np.stack([mean_rgb[ys, xs] for ys, xs in quad_slices], axis=0)

    best = np.argmin(quad_vars, axis=0)
    kuwahara = np.take_along_axis(quad_means, best[None, ..., None], axis=0)[0]
    out = kuwahara * s + arr * (1.0 - s)
    return Image.fromarray(np.clip(np.rint(out), 0, 255).astype(np.uint8))


def lift_shadows(image: Image.Image, gamma: float = 0.85) -> Image.Image:
    """
    Apply a gentle gamma lift (< 1.0 brightens shadows) so dark regions don't crush to solid black.
    """
    lut = [int(round(((i / 255.0) ** gamma) * 255)) for i in range(256)]
    return image.point(lut * 3)


def enhance_for_eink(
    image: Image.Image,
    saturation: float = 1.2,
    contrast: float = 1.1,
) -> Image.Image:
    """
    Auto-contrast and gently boost color saturation & contrast for reflective e-ink.
    """
    image = ImageOps.autocontrast(image, cutoff=1)
    image = ImageEnhance.Color(image).enhance(saturation)
    image = ImageEnhance.Contrast(image).enhance(contrast)
    return image


def build_spectra6_palette(
    palette_saturation: float = 0.5,
    desaturated_palette: Optional[list[tuple[int, int, int]]] = None,
) -> Image.Image:
    """
    Build a 6-color Pillow palette image blended between measured (0.0) and idealized (1.0) RGB.
    """
    base_desat = desaturated_palette if desaturated_palette is not None else DESATURATED_PALETTE
    s = max(0.0, min(1.0, palette_saturation))
    flat: list[int] = []
    for sat, desat in zip(SATURATED_PALETTE, base_desat):
        r = int(round(sat[0] * s + desat[0] * (1.0 - s)))
        g = int(round(sat[1] * s + desat[1] * (1.0 - s)))
        b = int(round(sat[2] * s + desat[2] * (1.0 - s)))
        flat.extend([r, g, b])

    # Only include the 6 real colors (padding with [0, 0, 0] would let Pillow
    # quantize dark pixels to index 6 when calibrated black is > (0, 0, 0)).
    palette_image = Image.new("P", (1, 1))
    palette_image.putpalette(flat)
    return palette_image


def convert_to_ink_format(
    image: Image.Image,
    palette_saturation: float = 0.5,
    desaturated_palette: Optional[list[tuple[int, int, int]]] = None,
) -> Image.Image:
    """
    Apply Floyd-Steinberg dithering to map an RGB image to the 6-color Spectra 6 palette.
    Returns a "P" mode image whose pixel values are palette indices 0..5.
    """
    palette_image = build_spectra6_palette(palette_saturation, desaturated_palette)
    return image.convert("RGB").quantize(
        palette=palette_image,
        dither=Image.Dither.FLOYDSTEINBERG,
    )

def convert_to_bytes(image: Image.Image) -> bytes:
    """
    Convert a "P" mode image to the InkFrame .ink binary format.
    Each pixel is represented by 4 bits (nibble), so two pixels are packed into one byte.
    The output is a bytes object containing the packed pixel data.
    """
    if image.mode != "P":
        raise ValueError("Image must be in 'P' mode with palette indices.")

    width, height = image.size
    pixel_data = image.tobytes()
    packed_data = bytearray()

    for y in range(height):
        for x in range(0, width, 2):
            # Map palette indices 0..5 to Spectra 6 hardware nibbles (0x4 is unused)
            p1 = PALETTE_TO_NIBBLE[pixel_data[y * width + x]]
            p2 = PALETTE_TO_NIBBLE[pixel_data[y * width + x + 1]] if x + 1 < width else 0
            # Pack two 4-bit pixels into one byte
            packed_byte = (p1 << 4) | (p2 & 0x0F)
            packed_data.append(packed_byte)

    return bytes(packed_data)

def format_header(width: int, height: int, is_portrait: bool = False) -> bytes:
    """
        typedef struct __attribute__((packed)) {
            char     magic[4];    // "INK6"
            uint8_t  version;     // 1
            uint8_t  flags;       // bit 0: 0 = landscape, 1 = portrait (metadata only); bits 1..7: 0
            uint16_t width;       // 800
            uint16_t height;      // 480
            uint8_t  bpp;         // 4 (bits per pixel, 2 pixels per byte)
            uint8_t  compression; // 0 = raw uncompressed (reserved for future use)
            uint32_t crc32;       // Optional CRC32 of payload (0 = skip verification)
        } ink_header_t;           // Total: 16 bytes
    """
    magic = b"INK6"
    version = 1
    flags = 1 if is_portrait else 0
    bpp = 4
    compression = 0
    crc32 = 0

    header = bytearray()
    header.extend(magic)
    header.append(version)
    header.append(flags)
    header.extend(width.to_bytes(2, "little"))
    header.extend(height.to_bytes(2, "little"))
    header.append(bpp)
    header.append(compression)
    header.extend(crc32.to_bytes(4, "little"))

    return bytes(header)

def save_ink_file(image: Image.Image, output_path: Path, is_portrait: bool = False) -> None:
    """
    Save a "P" mode image to the InkFrame .ink binary format.
    """
    if image.mode != "P":
        raise ValueError("Image must be in 'P' mode with palette indices.")

    width, height = image.size
    header = format_header(width, height, is_portrait=is_portrait)
    payload = convert_to_bytes(image)

    with open(output_path, "wb") as f:
        f.write(header)
        f.write(payload)

def main() -> None:
    parser = argparse.ArgumentParser(description="Convert images to InkFrame .ink format.")

    input_group = parser.add_mutually_exclusive_group(required=True)

    # input a single file
    input_group.add_argument(
        "-f",
        "--file",
        type=Path,
        help="Path to the image file to convert.",
    )

    # input a directory of files
    input_group.add_argument(
        "-d",
        "--directory",
        type=Path,
        help="Path to the directory containing images to convert.",
    )

    # output location
    parser.add_argument(
        "-o",
        "--output",
        type=Path,
        required=True,
        help="Path to the output directory where converted .ink files will be saved.",
    )

    parser.add_argument(
        "--preview",
        action="store_true",
        help="Also save a dithered PNG preview alongside each .ink file.",
    )

    parser.add_argument(
        "--painted",
        action="store_true",
        help="Apply a Kuwahara painterly filter and richer color grading before dithering.",
    )

    parser.add_argument(
        "--paint-radius",
        type=int,
        default=1,
        help="Brush radius for --painted mode (default: 1; try 2-3 for bolder strokes).",
    )

    parser.add_argument(
        "--paint-strength",
        type=float,
        default=0.35,
        help="Blend strength for --painted mode from 0.0 to 1.0 (default: 0.35).",
    )

    parser.add_argument(
        "--config",
        type=Path,
        default=DEFAULT_PALETTE_PATH,
        help=f"Path to palette YAML config (default: {DEFAULT_PALETTE_PATH}).",
    )

    parser.add_argument(
        "--orientation",
        choices=("auto", ORIENTATION_LANDSCAPE, ORIENTATION_PORTRAIT),
        default="auto",
        help="Target orientation: auto-detect from aspect ratio, or force landscape/portrait (default: auto).",
    )

    parser.add_argument(
        "--portrait-rotate",
        choices=("cw", "ccw"),
        default="cw",
        help="90-degree rotation direction when packing portrait images into 800x480 (default: cw).",
    )

    parser.add_argument(
        "--framed",
        action="store_true",
        help=(
            f"Fit images into the calibrated {FRAMED_WINDOW_SIZE[0]}x{FRAMED_WINDOW_SIZE[1]} "
            f"frame cutout (5 3/8\" x 3 3/8\" + 1/8\" bleed, offset dy={FRAMED_OFFSET_Y:+d} px) "
            "padded to 800x480."
        ),
    )

    parser.add_argument(
        "--frame-border",
        choices=("white", "black"),
        default="white",
        help="Padding color outside the --framed cutout area (default: white).",
    )

    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    calibrated_palette = load_palette_config(args.config)

    if args.file:
        files = [args.file]
    else:
        files = sorted(
            p
            for p in args.directory.iterdir()
            if p.is_file() and not p.name.startswith(".") and p.suffix.lower() in SUPPORTED_EXTS
        )

    for src in files:
        with Image.open(src) as img:
            orientation = (
                detect_orientation(img) if args.orientation == "auto" else args.orientation
            )
            is_portrait = orientation == ORIENTATION_PORTRAIT

            target_size = None
            if args.framed:
                fw, fh = FRAMED_WINDOW_SIZE
                target_size = (fh, fw) if is_portrait else (fw, fh)

            processed = resize_image(img, orientation=orientation, target_size=target_size)
            if args.painted:
                processed = apply_painted_effect(
                    processed,
                    radius=args.paint_radius,
                    strength=args.paint_strength,
                )
                processed = lift_shadows(processed)
                processed = enhance_for_eink(processed)
            else:
                processed = sharpen_image(processed)
                processed = lift_shadows(processed)
                processed = enhance_for_eink(processed)
            dithered = convert_to_ink_format(
                processed,
                desaturated_palette=calibrated_palette,
            )

            panel_img = (
                rotate_for_panel(dithered, portrait_rotate=args.portrait_rotate)
                if is_portrait
                else dithered
            )

            if args.framed:
                panel_img = place_in_frame_window(
                    panel_img,
                    offset_x=FRAMED_OFFSET_X,
                    offset_y=FRAMED_OFFSET_Y,
                    border=args.frame_border,
                )

            out_dir = args.output / orientation
            out_dir.mkdir(parents=True, exist_ok=True)

            ink_path = out_dir / f"{src.stem}{FILE_EXTENSION}"
            save_ink_file(panel_img, ink_path, is_portrait=is_portrait)
            print(f"Saved [{orientation}]: {ink_path} ({ink_path.stat().st_size} bytes)")

            if args.preview:
                preview_path = out_dir / f"{src.stem}_preview.png"
                if args.framed:
                    preview_img = (
                        panel_img.transpose(
                            Image.Transpose.ROTATE_90
                            if args.portrait_rotate == "cw"
                            else Image.Transpose.ROTATE_270
                        )
                        if is_portrait
                        else panel_img
                    )
                    preview_img.convert("RGB").save(preview_path)
                else:
                    dithered.convert("RGB").save(preview_path)
                print(f"Saved preview: {preview_path}")


if __name__ == "__main__":
    main()


