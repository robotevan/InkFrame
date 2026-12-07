from pathlib import Path

import yaml

DEFAULT_PALETTE_PATH = Path(__file__).parent / "palette.yaml"

COLOR_ORDER: list[tuple[str, int]] = [
    ("black", 0x0),
    ("white", 0x1),
    ("yellow", 0x2),
    ("red", 0x3),
    ("blue", 0x5),
    ("green", 0x6),
]

DEFAULT_DESATURATED_PALETTE: list[tuple[int, int, int]] = [
    (0, 0, 0),        # 0: Black  (0x0)
    (161, 164, 165),  # 1: White  (0x1)
    (208, 190, 71),   # 2: Yellow (0x2)
    (156, 72, 75),    # 3: Red    (0x3)
    (61, 59, 94),     # 4: Blue   (0x5)
    (58, 91, 70),     # 5: Green  (0x6)
]


def save_palette_config(
    palette: list[tuple[int, int, int]],
    path: Path = DEFAULT_PALETTE_PATH,
) -> None:
    """Write a 6-color Spectra 6 palette to a YAML config file."""
    if len(palette) != len(COLOR_ORDER):
        raise ValueError(f"Expected {len(COLOR_ORDER)} palette colors, got {len(palette)}")

    lines = [
        "# Calibrated Spectra 6 display palette (measured RGB per hardware color)",
        "palette:",
    ]
    for (name, nibble), (r, g, b) in zip(COLOR_ORDER, palette):
        lines.append(f"  {name}: [{int(r)}, {int(g)}, {int(b)}]  # 0x{nibble:x}")

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def load_palette_config(
    path: Path = DEFAULT_PALETTE_PATH,
) -> list[tuple[int, int, int]]:
    """
    Load the 6-color Spectra 6 palette from YAML if it exists;
    otherwise return DEFAULT_DESATURATED_PALETTE without creating the file.
    """
    if not path.exists():
        return list(DEFAULT_DESATURATED_PALETTE)

    data = yaml.safe_load(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict) or not isinstance(data.get("palette"), dict):
        raise ValueError(f"Invalid palette config format in {path}")

    pal_map = data["palette"]
    palette: list[tuple[int, int, int]] = []
    for name, _ in COLOR_ORDER:
        if name not in pal_map:
            raise ValueError(f"Missing color '{name}' in {path}")
        rgb = pal_map[name]
        if not isinstance(rgb, list) or len(rgb) != 3:
            raise ValueError(f"Color '{name}' in {path} must be a [R, G, B] list")
        palette.append((int(rgb[0]), int(rgb[1]), int(rgb[2])))

    return palette
