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

from pathlib import Path

from PIL import Image

import calibrate_palette as cp
import palette_config as pc


def _make_6band_image(colors: list[tuple[int, int, int]], orientation: str = "vertical") -> Image.Image:
    w, h = 600, 300
    img = Image.new("RGB", (w, h))
    for i, c in enumerate(colors):
        if orientation == "vertical":
            x0, x1 = i * 100, (i + 1) * 100
            img.paste(c, (x0, 0, x1, h))
        else:
            y0, y1 = i * 50, (i + 1) * 50
            img.paste(c, (0, y0, w, y1))
    return img


def test_extract_palette_vertical() -> None:
    expected = [
        (12, 14, 15),
        (165, 168, 170),
        (210, 192, 70),
        (158, 70, 74),
        (60, 58, 95),
        (56, 92, 68),
    ]
    img = _make_6band_image(expected, orientation="vertical")
    palette, boxes = cp.extract_palette(img, orientation="vertical", blur_radius=6.0, margin=0.2)
    assert palette == expected
    assert len(boxes) == 6


def test_extract_palette_horizontal() -> None:
    expected = [
        (10, 10, 10),
        (180, 180, 180),
        (200, 185, 65),
        (150, 65, 70),
        (55, 55, 90),
        (50, 88, 65),
    ]
    img = _make_6band_image(expected, orientation="horizontal")
    palette, _ = cp.extract_palette(img, orientation="horizontal", blur_radius=4.0, margin=0.2)
    assert palette == expected


def test_format_palette_snippet_and_debug_image(tmp_path: Path) -> None:
    colors = [(0, 0, 0), (160, 160, 160), (200, 190, 70), (150, 70, 75), (60, 60, 95), (55, 90, 70)]
    img = _make_6band_image(colors)
    palette, boxes = cp.extract_palette(img)
    snippet = cp.format_palette_snippet(palette)
    assert "DESATURATED_PALETTE = [" in snippet
    assert "# 0: Black  (0x0)" in snippet
    assert "# 5: Green  (0x6)" in snippet

    debug_path = tmp_path / "debug.png"
    cp.save_debug_image(img, palette, boxes, debug_path)
    assert debug_path.exists()


def test_palette_config_falls_back_to_defaults_and_overwrites(tmp_path: Path) -> None:
    cfg = tmp_path / "palette.yaml"
    assert not cfg.exists()

    # Falls back to defaults without creating the file
    loaded = pc.load_palette_config(cfg)
    assert not cfg.exists()
    assert loaded == pc.DEFAULT_DESATURATED_PALETTE

    # Saving calibrated values creates/overwrites and is loaded on next read
    custom = [(5, 5, 5), (170, 172, 175), (215, 195, 68), (160, 68, 72), (58, 56, 92), (52, 89, 66)]
    pc.save_palette_config(custom, cfg)
    assert cfg.exists()
    assert pc.load_palette_config(cfg) == custom


def test_build_calibration_image_bands() -> None:
    img = cp.build_calibration_image(600, 300, orientation="vertical")
    assert img.mode == "P"
    assert img.size == (600, 300)
    for i in range(6):
        assert img.getpixel((i * 100 + 50, 150)) == i

    img_h = cp.build_calibration_image(600, 300, orientation="horizontal")
    for i in range(6):
        assert img_h.getpixel((300, i * 50 + 25)) == i
