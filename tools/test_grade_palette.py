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

import json
from pathlib import Path

import numpy as np
from PIL import Image
import pytest

import grade_palette as gp


def _make_anchored_gradient(
    c1: tuple[int, int, int],
    c2: tuple[int, int, int],
    size: tuple[int, int] = (400, 240),
) -> Image.Image:
    w, h = size
    t = np.linspace(0.0, 1.0, w)[None, :, None]
    arr = (np.array(c1) * (1.0 - t) + np.array(c2) * t).repeat(h, axis=0)
    arr = np.clip(arr, 0, 255).astype(np.uint8)
    # Add small black/white anchors like a normally exposed photo so autocontrast
    # doesn't stretch narrow gradients across the whole 0..255 gamut.
    arr[:10, :] = 0
    arr[-10:, :] = 255
    return Image.fromarray(arr)


def test_oklab_black_and_white_endpoints() -> None:
    endpoints = np.array([[0, 0, 0], [255, 255, 255]], dtype=np.uint8)
    lab = gp.srgb_to_oklab(endpoints)
    assert np.allclose(lab[0], [0.0, 0.0, 0.0], atol=1e-6)
    assert np.allclose(lab[1], [1.0, 0.0, 0.0], atol=1e-4)


def test_score_to_grade_boundaries() -> None:
    assert gp.score_to_grade(95.0) == "A+"
    assert gp.score_to_grade(86.0) == "A"
    assert gp.score_to_grade(80.0) == "A-"
    assert gp.score_to_grade(70.0) == "B"
    assert gp.score_to_grade(50.0) == "C-"
    assert gp.score_to_grade(42.0) == "D"
    assert gp.score_to_grade(25.0) == "F"


def test_native_palette_and_warm_colors_outscore_out_of_gamut_hues() -> None:
    # Bold red/yellow matches Spectra 6 far better than vivid purple/magenta or cyan
    warm = _make_anchored_gradient((220, 40, 20), (235, 210, 30))
    cyan = _make_anchored_gradient((0, 200, 220), (20, 140, 170))
    purple = _make_anchored_gradient((190, 40, 210), (120, 30, 180))

    r_warm = gp.grade_image(warm, path_label="warm")
    r_cyan = gp.grade_image(cyan, path_label="cyan")
    r_purple = gp.grade_image(purple, path_label="purple")

    assert 0.0 <= r_purple.score < r_cyan.score < r_warm.score <= 100.0
    assert r_warm.score >= 70.0
    assert r_purple.score < 50.0
    assert r_warm.hue_score > r_purple.hue_score + 30.0


def test_high_contrast_bw_outscores_flat_mid_gray() -> None:
    bw_arr = np.zeros((240, 400, 3), dtype=np.uint8)
    bw_arr[:, 200:] = 255
    bw = Image.fromarray(bw_arr)
    gray = Image.new("RGB", (400, 240), (128, 128, 128))

    r_bw = gp.grade_image(bw, path_label="bw")
    r_gray = gp.grade_image(gray, path_label="gray")

    assert r_bw.score > r_gray.score + 20.0
    assert r_bw.direct_match_score > r_gray.direct_match_score
    assert abs(sum(r_bw.palette_usage.values()) - 100.0) <= 0.5


def test_cli_directory_sorting_filter_copy_and_json(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    capsys: pytest.CaptureFixture[str],
) -> None:
    in_dir = tmp_path / "photos"
    copy_dir = tmp_path / "picked"
    in_dir.mkdir()

    # Create a strong-match landscape photo and a poor-match purple portrait photo
    good = _make_anchored_gradient((220, 40, 20), (235, 210, 30), size=(600, 360))
    bad = _make_anchored_gradient((190, 40, 210), (120, 30, 180), size=(360, 600))
    good.save(in_dir / "good.png")
    bad.save(in_dir / "bad.png")

    monkeypatch.setattr(
        "sys.argv",
        [
            "grade_palette.py",
            "-d",
            str(in_dir),
            "--min-score",
            "65",
            "--copy-to",
            str(copy_dir),
            "--json",
        ],
    )
    gp.main()

    payload = json.loads(capsys.readouterr().out)
    assert len(payload) == 1
    assert Path(payload[0]["path"]).name == "good.png"
    assert payload[0]["orientation"] == "landscape"
    assert payload[0]["score"] >= 65.0
    assert (copy_dir / "good.png").is_file()
    assert not (copy_dir / "bad.png").exists()
