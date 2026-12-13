# InkFrame — SD Card & `.ink` Data Format Specification

Target panel: **Pimoroni Inky Impression 7.3" (2025 Edition)** — 800×480 E Ink Spectra 6 (`E673` / `GDEP073E01`).

---

## 1. SD Card Layout (FAT32, Read-Only)

```text
/
└── images/
    ├── landscape/
    │   ├── 0001.ink
    │   └── ...
    └── portrait/
        ├── 0001.ink
        └── ...
```

- **Read-only mount**: The firmware never writes to the SD card, avoiding FAT32 corruption on low-battery brownouts.
- **Directory-based orientation**: Landscape and portrait images live in `/images/landscape/` and `/images/portrait/` so the ESP32 only needs `readdir()` to count and pick a file (zero extra `fopen()` calls). If the active folder is missing or empty, the firmware falls back to the other subfolder (and then `/images/` root).
- **File filtering**: Match `*.ink` files, ignore hidden/AppleDouble dotfiles (`.*`, such as macOS `._0001.ink`), and validate the 16-byte header on the chosen file before refreshing the display.

---

## 2. `.ink` Binary Format (v1)

Designed for zero-copy SPI DMA streaming directly into the Spectra 6 `DTM` (`0x10`) command with zero pixel conversion or rotation on the ESP32-S3.

### Header (16 bytes, little-endian)

```c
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
```

### Payload (192,000 bytes)

- **Dimensions**: `800 × 480` pixels, ordered top-to-bottom (`y = 0..479`), left-to-right (`x = 0..799`).
- **Scanline width**: `400` bytes per row (`400 × 480 = 192,000` bytes).
- **Total file size**: `192,016` bytes (`16` + `192,000`).
- **Pixel packing** (4 bits per pixel, 2 pixels per byte):
  ```c
  byte = (pixel_even << 4) | (pixel_odd & 0x0F);
  ```
- **Spectra 6 native palette nibbles**:

  | Nibble | Color |
  | :---: | :--- |
  | `0x0` | Black |
  | `0x1` | White |
  | `0x2` | Yellow |
  | `0x3` | Red |
  | `0x5` | Blue |
  | `0x6` | Green |

  *(Nibble `0x4` is unused in the Spectra 6 hardware palette.)*

---

## 3. ESP32-S3 Shared-Bus Transfer Pipeline

No PSRAM is required. Because the microSD card and display share `SPI2_HOST`, the firmware loads the frame from SD before starting the display's `DTM1` burst:

1. Open `/sdcard/images/<landscape|portrait>/<file>.ink` and read the 16-byte `ink_header_t`.
2. Verify `magic == "INK6"`, `version == 1`, `width == 800`, `height == 480`, `bpp == 4`, `compression == 0` (and CRC32 if `crc32 != 0`).
3. Allocate a **192,000-byte** `MALLOC_CAP_DMA` buffer in internal SRAM, read the full payload from SD (`fread`), close the file, and unmount the SD card (`sdcard_deinit()`).
4. Call `spectra6_draw_frame()` to send `DTM1` (`0x10`) followed by **48 × 4,000-byte** zero-copy GDMA chunks over `SPI2` (with hardware `CS` held low via `SPI_TRANS_CS_KEEP_ACTIVE`).
5. Trigger refresh (`PON` → `BTST2` → `DRF`), enter ESP32-S3 light sleep on `EPD_BUSY` (`GPIO8`), run `POF` + `DSLP`, free the buffer, and enter ESP32-S3 deep sleep.

See [architecture.md](architecture.md) for the full wake-to-sleep lifecycle, shuffle algorithm, and power design.

---

## 4. Runtime State (`RTC_DATA_ATTR`)

All mutable runtime state lives in ESP32-S3 RTC slow memory (survives deep sleep with zero flash wear and zero SD writes):

```c
#define INKFRAME_RTC_MAGIC 0x494E4B36u /* "INK6" */

typedef struct {
    uint32_t magic;        /* Re-initialized on cold boot */
    uint32_t shuffle_seed; /* Bijective shuffle seed */
    uint32_t shuffle_pos;  /* Position within [0, last_count - 1] */
    uint32_t last_count;   /* Matching image count in current cycle */
    uint8_t  orientation;  /* 0 = landscape, 1 = portrait */
} inkframe_rtc_state_t;
```

On a cold power-on (e.g., battery swap), `magic` is invalid and the struct re-initializes with a fresh hardware RNG seed (`esp_random()`).
