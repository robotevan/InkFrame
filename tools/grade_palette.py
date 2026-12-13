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
from dataclasses import asdict, dataclass
import json
from pathlib import Path
import shutil
from typing import Optional

import numpy as np
from PIL import Image

from ink_convert import (
    SATURATED_PALETTE,
    SUPPORTED_EXTS,
    apply_painted_effect,
    build_spectra6_palette,
    convert_to_ink_format,
    detect_orientation,
    enhance_for_eink,
    lift_shadows,
    resize_image,
    sharpen_image,
)
from palette_config import COLOR_ORDER, DEFAULT_PALETTE_PATH, load_palette_config

# 1D binomial kernel [1, 6, 15, 20, 15, 6, 1] / 64 (sigma ~= 1.22 px) applied
# separably in RGB to approximate eye-blending of adjacent e-ink dots.
_BLUR_KERNEL = np.array([1, 6, 15, 20, 15, 6, 1], dtype=np.float64) / 64.0

_GRADE_THRESHOLDS: tuple[tuple[float, str], ...] = (
    (90.0, "A+"),
    (85.0, "A"),
    (80.0, "A-"),
    (75.0, "B+"),
    (70.0, "B"),
    (65.0, "B-"),
    (60.0, "C+"),
    (55.0, "C"),
    (50.0, "C-"),
    (40.0, "D"),
    (0.0, "F"),
)


@dataclass
class GradeResult:
    path: str
    orientation: str
    score: float
    grade: str
    fidelity_score: float
    direct_match_score: float
    hue_score: float
    palette_usage: dict[str, float]
    note: str


def srgb_to_linear(rgb: np.ndarray) -> np.ndarray:
    """Convert sRGB values in [0, 255] to linear RGB in [0, 1]."""
    c = np.clip(rgb.astype(np.float64) / 255.0, 0.0, 1.0)
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def linear_to_oklab(lin: np.ndarray) -> np.ndarray:
    """Convert linear RGB array (..., 3) in [0, 1] to perceptual OKLab (L, a, b)."""
    r = lin[..., 0]
    g = lin[..., 1]
    b = lin[..., 2]

    l = 0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b
    m = 0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b
    s = 0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b

    l_ = np.cbrt(np.maximum(l, 0.0))
    m_ = np.cbrt(np.maximum(m, 0.0))
    s_ = np.cbrt(np.maximum(s, 0.0))

    L = 0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_
    a = 1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_
    b_ch = 0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_
    return np.stack((L, a, b_ch), axis=-1)


def srgb_to_oklab(rgb: np.ndarray) -> np.ndarray:
    """Convert sRGB array (..., 3) in [0, 255] to OKLab."""
    return linear_to_oklab(srgb_to_linear(rgb))


def _blur_1d(arr: np.ndarray, axis: int) -> np.ndarray:
    """Apply _BLUR_KERNEL along one spatial axis with edge padding."""
    pad = len(_BLUR_KERNEL) // 2
    pad_width = [(0, 0)] * arr.ndim
    pad_width[axis] = (pad, pad)
    padded = np.pad(arr, pad_width, mode="edge")

    out = np.zeros_like(arr)
    n = arr.shape[axis]
    for i, weight in enumerate(_BLUR_KERNEL):
        slices = [slice(None)] * arr.ndim
        slices[axis] = slice(i, i + n)
        out += weight * padded[tuple(slices)]
    return out


def blur_rgb(rgb: np.ndarray) -> np.ndarray:
    """Apply separable 2D blur in RGB to model viewing-distance dot blending."""
    return _blur_1d(_blur_1d(rgb, axis=0), axis=1)


def get_effective_palette_rgb(
    palette_saturation: float = 0.5,
    desaturated_palette: Optional[list[tuple[int, int, int]]] = None,
) -> np.ndarray:
    """Return the (6, 3) uint8 palette used by ink_convert.build_spectra6_palette."""
    pal_img = build_spectra6_palette(palette_saturation, desaturated_palette)
    flat = pal_img.getpalette()[: 6 * 3]
    return np.array(flat, dtype=np.uint8).reshape(6, 3)


def normalize_palette_rgb(palette_rgb: np.ndarray) -> np.ndarray:
    """
    White-point normalize the 6-color display palette in sRGB so the panel's
    paper white maps to (255, 255, 255) and black maps to (0, 0, 0).
    """
    pal = palette_rgb.astype(np.float64)
    pal_black = pal[0]
    pal_white = pal[1]
    span = np.maximum(pal_white - pal_black, 1.0)
    return np.clip((pal - pal_black) / span * 255.0, 0.0, 255.0)


def score_to_grade(score: float) -> str:
    """Convert a 0-100 numeric score to a letter grade (A+ through F)."""
    for threshold, letter in _GRADE_THRESHOLDS:
        if score >= threshold:
            return letter
    return "F"


def _summarize_result(
    fidelity_score: float,
    direct_match_score: float,
    hue_score: float,
) -> str:
    """Return a concise diagnostic note explaining what helps or hurts the match."""
    if fidelity_score >= 82.0 and hue_score >= 80.0 and direct_match_score >= 65.0:
        return "Strong Spectra 6 match"
    if hue_score < 60.0:
        return "Out-of-gamut hues (e.g. purple/cyan/pink shift)"
    if fidelity_score < 65.0:
        return "Noticeable color shift after dithering"
    if direct_match_score < 50.0:
        return "Heavy midtone/pastel dithering (grainy)"
    return "Good match with moderate dithering"


def grade_image(
    image: Image.Image,
    path_label: str = "<image>",
    palette_saturation: float = 0.5,
    desaturated_palette: Optional[list[tuple[int, int, int]]] = None,
    painted: bool = False,
    paint_radius: int = 1,
    paint_strength: float = 0.35,
    orientation: str = "auto",
) -> GradeResult:
    """
    Grade how well an image matches the 6-color Spectra 6 palette.

    Combines three perceptual metrics in OKLab:
      - fidelity_score (50%): color accuracy of eye-blended dithered output
      - direct_match_score (30%): proximity of pixels to native 6 ink colors
      - hue_score (20%): chromaticity/hue preservation (penalizes hue shifts)
    """
    resolved_orient = detect_orientation(image) if orientation == "auto" else orientation
    processed = resize_image(image, orientation=resolved_orient)
    if painted:
        processed = apply_painted_effect(
            processed,
            radius=paint_radius,
            strength=paint_strength,
        )
    else:
        processed = sharpen_image(processed)
    processed = lift_shadows(processed)
    processed = enhance_for_eink(processed)

    dithered = convert_to_ink_format(
        processed,
        palette_saturation=palette_saturation,
        desaturated_palette=desaturated_palette,
    )

    indices = np.asarray(dithered, dtype=np.uint8)
    palette_rgb = get_effective_palette_rgb(palette_saturation, desaturated_palette)
    palette_norm = normalize_palette_rgb(palette_rgb)
    palette_lab = srgb_to_oklab(palette_norm)

    # 1. Eye-blended dithered fidelity (blur in sRGB to match Pillow FS space, score in OKLab)
    target_rgb = np.asarray(processed, dtype=np.float64)
    dithered_rgb = palette_norm[indices]

    target_blur_lab = srgb_to_oklab(blur_rgb(target_rgb))
    dithered_blur_lab = srgb_to_oklab(blur_rgb(dithered_rgb))

    delta_lab = target_blur_lab - dithered_blur_lab
    delta_e = np.linalg.norm(delta_lab, axis=-1)
    # Blend mean and 90th-percentile error so localized bad hues aren't masked
    eff_de = 0.65 * float(np.mean(delta_e)) + 0.35 * float(np.percentile(delta_e, 90))
    fidelity_score = float(np.clip(100.0 * np.exp(-4.5 * eff_de), 0.0, 100.0))

    # 2. Hue / chromaticity preservation (OKLab a/b plane error)
    delta_ab = np.linalg.norm(delta_lab[..., 1:], axis=-1)
    eff_ab = 0.60 * float(np.mean(delta_ab)) + 0.40 * float(np.percentile(delta_ab, 90))
    hue_score = float(np.clip(100.0 * np.exp(-6.5 * eff_ab), 0.0, 100.0))

    # 3. Direct proximity to nearest of the 6 native ink colors (grain predictor)
    target_lab = srgb_to_oklab(target_rgb)
    # Compute squared distance to each of the 6 palette colors without large 4D alloc
    min_dist_sq = np.full(target_lab.shape[:2], np.inf, dtype=np.float64)
    for k in range(len(SATURATED_PALETTE)):
        diff = target_lab - palette_lab[k]
        dist_sq = np.sum(diff * diff, axis=-1)
        np.minimum(min_dist_sq, dist_sq, out=min_dist_sq)
    mean_direct_de = float(np.mean(np.sqrt(min_dist_sq)))
    direct_match_score = float(np.clip(100.0 * np.exp(-2.6 * mean_direct_de), 0.0, 100.0))

    total_score = round(
        0.50 * fidelity_score + 0.30 * direct_match_score + 0.20 * hue_score,
        1,
    )
    fidelity_score = round(fidelity_score, 1)
    direct_match_score = round(direct_match_score, 1)
    hue_score = round(hue_score, 1)

    total_px = float(indices.size)
    counts = np.bincount(indices.ravel(), minlength=len(COLOR_ORDER))
    palette_usage = {
        name: round(100.0 * float(counts[i]) / total_px, 1)
        for i, (name, _) in enumerate(COLOR_ORDER)
    }

    return GradeResult(
        path=path_label,
        orientation=resolved_orient,
        score=total_score,
        grade=score_to_grade(total_score),
        fidelity_score=fidelity_score,
        direct_match_score=direct_match_score,
        hue_score=hue_score,
        palette_usage=palette_usage,
        note=_summarize_result(fidelity_score, direct_match_score, hue_score),
    )


def grade_file(
    path: Path,
    palette_saturation: float = 0.5,
    desaturated_palette: Optional[list[tuple[int, int, int]]] = None,
    painted: bool = False,
    paint_radius: int = 1,
    paint_strength: float = 0.35,
    orientation: str = "auto",
) -> GradeResult:
    """Open an image file and grade its match to the Spectra 6 palette."""
    with Image.open(path) as img:
        return grade_image(
            img,
            path_label=str(path),
            palette_saturation=palette_saturation,
            desaturated_palette=desaturated_palette,
            painted=painted,
            paint_radius=paint_radius,
            paint_strength=paint_strength,
            orientation=orientation,
        )


def collect_image_files(directory: Path, recursive: bool = False) -> list[Path]:
    """Return sorted supported image files in a directory."""
    iterator = directory.rglob("*") if recursive else directory.iterdir()
    return sorted(
        p
        for p in iterator
        if p.is_file() and not p.name.startswith(".") and p.suffix.lower() in SUPPORTED_EXTS
    )


def _format_table(results: list[GradeResult], show_details: bool = False) -> str:
    """Format graded results as a human-readable leaderboard table."""
    if not results:
        return "No matching images found."

    lines = [
        f"{'Grade':<5} {'Score':>5}  {'Fidel':>5} {'Direct':>6} {'Hue':>5}  {'Orient':<9}  {'File'}",
        "-" * 78,
    ]
    for r in results:
        name = Path(r.path).name
        lines.append(
            f"{r.grade:<5} {r.score:5.1f}  {r.fidelity_score:5.1f} {r.direct_match_score:6.1f} "
            f"{r.hue_score:5.1f}  {r.orientation:<9}  {name}  ({r.note})"
        )
        if show_details:
            usage = "  ".join(f"{k}:{v:4.1f}%" for k, v in r.palette_usage.items())
            lines.append(f"      inks: {usage}")
    return "\n".join(lines)


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Grade images on how well they match the Spectra 6 e-ink color palette."
    )

    input_group = parser.add_mutually_exclusive_group(required=True)
    input_group.add_argument(
        "-f",
        "--file",
        type=Path,
        help="Path to a single image file to grade.",
    )
    input_group.add_argument(
        "-d",
        "--directory",
        type=Path,
        help="Directory of images to grade (sorted best-to-worst).",
    )

    parser.add_argument(
        "-r",
        "--recursive",
        action="store_true",
        help="Recursively scan subdirectories when using -d/--directory.",
    )
    parser.add_argument(
        "--config",
        type=Path,
        default=DEFAULT_PALETTE_PATH,
        help=f"Path to palette YAML config (default: {DEFAULT_PALETTE_PATH}).",
    )
    parser.add_argument(
        "--palette-saturation",
        type=float,
        default=0.5,
        help="Blend between measured (0.0) and idealized (1.0) palette (default: 0.5).",
    )
    parser.add_argument(
        "--painted",
        action="store_true",
        help="Evaluate images using ink_convert.py's --painted preprocessing.",
    )
    parser.add_argument(
        "--paint-radius",
        type=int,
        default=1,
        help="Brush radius for --painted mode (default: 1).",
    )
    parser.add_argument(
        "--paint-strength",
        type=float,
        default=0.35,
        help="Blend strength for --painted mode (default: 0.35).",
    )
    parser.add_argument(
        "--orientation",
        choices=("auto", "landscape", "portrait"),
        default="auto",
        help="Target orientation (default: auto).",
    )
    parser.add_argument(
        "--min-score",
        type=float,
        default=None,
        help="Only output/copy images with score >= MIN_SCORE (0-100).",
    )
    parser.add_argument(
        "--copy-to",
        type=Path,
        default=None,
        help="Copy listed (passing) images to this directory.",
    )
    parser.add_argument(
        "--details",
        action="store_true",
        help="Show per-color Spectra 6 ink usage percentages for each image.",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        dest="as_json",
        help="Print results as JSON.",
    )

    args = parser.parse_args()
    calibrated_palette = load_palette_config(args.config)

    if args.file:
        files = [args.file]
    else:
        files = collect_image_files(args.directory, recursive=args.recursive)

    results = [
        grade_file(
            p,
            palette_saturation=args.palette_saturation,
            desaturated_palette=calibrated_palette,
            painted=args.painted,
            paint_radius=args.paint_radius,
            paint_strength=args.paint_strength,
            orientation=args.orientation,
        )
        for p in files
    ]

    results.sort(key=lambda r: r.score, reverse=True)

    if args.min_score is not None:
        results = [r for r in results if r.score >= args.min_score]

    if args.copy_to is not None:
        args.copy_to.mkdir(parents=True, exist_ok=True)
        for r in results:
            src = Path(r.path)
            shutil.copy2(src, args.copy_to / src.name)

    if args.as_json:
        print(json.dumps([asdict(r) for r in results], indent=2))
    else:
        print(_format_table(results, show_details=args.details))


if __name__ == "__main__":
    main()
