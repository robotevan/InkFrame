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

import struct
from pathlib import Path

import pytest
from PIL import Image

import ink_convert as ic


def test_resize_image_dimensions_and_rgb() -> None:
    src = Image.new("RGBA", (600, 1200), (100, 150, 200, 255))
    out = ic.resize_image(src)
    assert out.size == (800, 480)
    assert out.mode == "RGB"


def test_lift_shadows_brightens_midtones_and_preserves_endpoints() -> None:
    img = Image.new("RGB", (3, 1))
    img.putpixel((0, 0), (0, 0, 0))
    img.putpixel((1, 0), (128, 128, 128))
    img.putpixel((2, 0), (255, 255, 255))

    out = ic.lift_shadows(img, gamma=0.85)
    assert out.getpixel((0, 0)) == (0, 0, 0)
    assert out.getpixel((1, 0))[0] > 128
    assert out.getpixel((2, 0)) == (255, 255, 255)


def test_build_spectra6_palette_endpoints() -> None:
    pal_desat = ic.build_spectra6_palette(0.0).getpalette()[:18]
    assert pal_desat == [c for rgb in ic.DESATURATED_PALETTE for c in rgb]

    pal_sat = ic.build_spectra6_palette(1.0).getpalette()[:18]
    assert pal_sat == [c for rgb in ic.SATURATED_PALETTE for c in rgb]


def test_convert_to_ink_format_mode_and_range() -> None:
    src = Image.new("RGB", (800, 480), (200, 120, 40))
    out = ic.convert_to_ink_format(src)
    assert out.mode == "P"
    assert out.size == (800, 480)
    assert max(out.tobytes()) <= 5


def test_convert_dark_pixels_with_calibrated_non_zero_black() -> None:
    # Regression: measured black > (0, 0, 0) must still quantize pure black to index 0
    calibrated = [
        (53, 42, 50),
        (211, 207, 191),
        (225, 198, 27),
        (150, 31, 11),
        (44, 87, 187),
        (84, 101, 83),
    ]
    dark = Image.new("RGB", (16, 16), (0, 0, 0))
    dithered = ic.convert_to_ink_format(dark, desaturated_palette=calibrated)
    assert max(dithered.tobytes()) <= 5
    packed = ic.convert_to_bytes(dithered)
    assert packed == bytes([0x00]) * (16 * 16 // 2)


def test_format_header_spec() -> None:
    hdr = ic.format_header(800, 480)
    assert len(hdr) == 16

    magic, version, flags, width, height, bpp, compression, crc32 = struct.unpack(
        "<4sBBHHBBI", hdr
    )
    assert magic == b"INK6"
    assert version == 1
    assert flags == 0
    assert width == 800
    assert height == 480
    assert bpp == 4
    assert compression == 0
    assert crc32 == 0


def test_convert_to_bytes_rejects_non_palette_mode() -> None:
    rgb = Image.new("RGB", (4, 2))
    with pytest.raises(ValueError):
        ic.convert_to_bytes(rgb)


def test_convert_to_bytes_packs_spectra6_nibbles() -> None:
    # 6 pixels covering palette indices 0..5
    # Spectra 6 hardware nibbles: [0x0, 0x1, 0x2, 0x3, 0x5, 0x6]
    # Packed pairs: (0x0, 0x1) -> 0x01, (0x2, 0x3) -> 0x23, (0x5, 0x6) -> 0x56
    img = Image.new("P", (6, 1))
    for x in range(6):
        img.putpixel((x, 0), x)

    assert ic.convert_to_bytes(img) == bytes([0x01, 0x23, 0x56])


def test_save_ink_file_exact_size_and_structure(tmp_path: Path) -> None:
    img = Image.new("P", (800, 480), color=1)  # solid white
    out_path = tmp_path / "test.ink"
    ic.save_ink_file(img, out_path)

    data = out_path.read_bytes()
    assert len(data) == 16 + 192_000
    assert data[:4] == b"INK6"
    assert data[16:] == bytes([0x11]) * 192_000


def test_apply_painted_effect_preserves_shape_and_sharp_edges() -> None:
    # Left half pure red, right half pure blue -> Kuwahara should keep the edge crisp
    img = Image.new("RGB", (40, 20), (255, 0, 0))
    for y in range(20):
        for x in range(20, 40):
            img.putpixel((x, y), (0, 0, 255))

    out = ic.apply_painted_effect(img, radius=3)
    assert out.size == (40, 20)
    assert out.mode == "RGB"
    # Pixels right on either side of the boundary remain unblurred
    assert out.getpixel((19, 10)) == (255, 0, 0)
    assert out.getpixel((20, 10)) == (0, 0, 255)


def test_detect_orientation_and_portrait_resize() -> None:
    portrait_src = Image.new("RGB", (600, 1200), (10, 20, 30))
    landscape_src = Image.new("RGB", (1200, 600), (10, 20, 30))
    square_src = Image.new("RGB", (800, 800), (10, 20, 30))

    assert ic.detect_orientation(portrait_src) == ic.ORIENTATION_PORTRAIT
    assert ic.detect_orientation(landscape_src) == ic.ORIENTATION_LANDSCAPE
    assert ic.detect_orientation(square_src) == ic.ORIENTATION_LANDSCAPE

    resized = ic.resize_image(portrait_src, orientation=ic.ORIENTATION_PORTRAIT)
    assert resized.size == (480, 800)


def test_rotate_for_panel_cw_and_ccw() -> None:
    # Mark top-left corner (0, 0) red on a 480x800 portrait image
    img = Image.new("P", (480, 800), color=1)
    img.putpixel((0, 0), 3)

    cw = ic.rotate_for_panel(img, portrait_rotate="cw")
    assert cw.size == (800, 480)
    assert cw.getpixel((799, 0)) == 3  # top-left rotates 90 deg CW -> top-right

    ccw = ic.rotate_for_panel(img, portrait_rotate="ccw")
    assert ccw.size == (800, 480)
    assert ccw.getpixel((0, 479)) == 3  # top-left rotates 90 deg CCW -> bottom-left


def test_format_header_portrait_flag() -> None:
    hdr = ic.format_header(800, 480, is_portrait=True)
    _, _, flags, width, height, _, _, _ = struct.unpack("<4sBBHHBBI", hdr)
    assert flags == 1
    assert (width, height) == (800, 480)


def test_cli_autodetects_orientation_subfolders(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    in_dir = tmp_path / "in"
    out_dir = tmp_path / "out"
    in_dir.mkdir()

    Image.new("RGB", (1000, 600), (200, 50, 50)).save(in_dir / "wide.png")
    Image.new("RGB", (600, 1000), (50, 50, 200)).save(in_dir / "tall.png")

    monkeypatch.setattr(
        "sys.argv",
        ["ink_convert.py", "-d", str(in_dir), "-o", str(out_dir), "--preview"],
    )
    ic.main()

    wide_ink = out_dir / "landscape" / "wide.ink"
    tall_ink = out_dir / "portrait" / "tall.ink"
    assert wide_ink.is_file()
    assert tall_ink.is_file()

    wide_data = wide_ink.read_bytes()
    tall_data = tall_ink.read_bytes()
    assert len(wide_data) == 16 + 192_000
    assert len(tall_data) == 16 + 192_000
    assert wide_data[5] == 0  # flags: landscape
    assert tall_data[5] == 1  # flags: portrait

    # Previews are saved upright
    with Image.open(out_dir / "landscape" / "wide_preview.png") as p_wide:
        assert p_wide.size == (800, 480)
    with Image.open(out_dir / "portrait" / "tall_preview.png") as p_tall:
        assert p_tall.size == (480, 800)


def test_place_in_frame_window_alignment_and_border() -> None:
    inner = Image.new("P", ic.FRAMED_WINDOW_SIZE, color=0)  # solid black
    inner.putpalette([c for rgb in ic.SATURATED_PALETTE for c in rgb])

    framed = ic.place_in_frame_window(inner)
    assert framed.size == (800, 480)
    # Left=50, Right=748, Top=33, Bottom=477
    assert framed.getpixel((49, 240)) == 1   # white border outside left
    assert framed.getpixel((50, 240)) == 0   # black inside left
    assert framed.getpixel((748, 240)) == 0  # black inside right
    assert framed.getpixel((749, 240)) == 1  # white border outside right
    assert framed.getpixel((400, 32)) == 1   # white border above top
    assert framed.getpixel((400, 33)) == 0   # black inside top
    assert framed.getpixel((400, 477)) == 0  # black inside bottom
    assert framed.getpixel((400, 478)) == 1  # white border below bottom


def test_cli_framed_outputs_padded_landscape_and_portrait(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    in_dir = tmp_path / "in"
    out_dir = tmp_path / "out"
    in_dir.mkdir()

    Image.new("RGB", (1000, 600), (0, 0, 0)).save(in_dir / "wide.png")
    Image.new("RGB", (600, 1000), (0, 0, 0)).save(in_dir / "tall.png")

    monkeypatch.setattr(
        "sys.argv",
        ["ink_convert.py", "-d", str(in_dir), "-o", str(out_dir), "--framed", "--preview"],
    )
    ic.main()

    for sub, name in (("landscape", "wide"), ("portrait", "tall")):
        data = (out_dir / sub / f"{name}.ink").read_bytes()
        assert len(data) == 16 + 192_000
        # Top-left corner (0, 0) in payload should be white border (nibble 0x1 -> byte 0x11)
        assert data[16] == 0x11
        # Center pixel (400, 240) should be black (nibble 0x0 -> byte 0x00)
        center_off = 16 + (240 * 400) + (400 // 2)
        assert data[center_off] == 0x00

    with Image.open(out_dir / "landscape" / "wide_preview.png") as p_wide:
        assert p_wide.size == (800, 480)
    with Image.open(out_dir / "portrait" / "tall_preview.png") as p_tall:
        assert p_tall.size == (480, 800)
