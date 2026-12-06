# InkFrame — SD Card & `.ink` Data Format Specification

Target panel: **Pimoroni Inky Impression 7.3" (2025 Edition)** — 800×480 E Ink Spectra 6 (`E673` / `GDEP073E01`).

---

## 1. SD Card Layout (FAT32, Read-Only)

```text
/
└── images/
    ├── 0001.ink
    ├── 0002.ink
    └── ...
```

- **Read-only mount**: The firmware never writes to the SD card, avoiding FAT32 corruption on low-battery brownouts.
- **File filtering**: Only scan `/images/*.ink`. Ignore hidden/AppleDouble dotfiles (`.*`, such as macOS `._0001.ink`) and validate the 16-byte header before refreshing the display.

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

## 3. ESP32-S3 Streaming Pipeline

No PSRAM is required. A single **4,000-byte** DMA-capable buffer in internal SRAM streams 10 scanlines at a time:

1. Open `/images/<file>.ink` and read the 16-byte `ink_header_t`.
2. Verify `magic == "INK6"`, `version == 1`, `width == 800`, `height == 480`, `bpp == 4`, `compression == 0`.
3. Send Spectra 6 `DTM` (`0x10`) command over SPI2.
4. Loop **48 times** (`48 × 4,000 = 192,000` bytes):
   - `fread(dma_buf, 1, 4000, f)` from SD card (SPI3).
   - `epd_write_data(dma_buf, 4000)` to display (SPI2 DMA).
5. Close file, trigger refresh (`DRF`, `0x12`), wait on `BUSY` interrupt, send display deep sleep (`POF` + `DSLP`), and enter ESP32-S3 deep sleep.

---

## 4. Runtime State (`RTC_DATA_ATTR`)

All mutable runtime state lives in ESP32-S3 RTC slow memory (survives deep sleep with zero flash wear and zero SD writes):

```c
RTC_DATA_ATTR uint32_t g_current_index;       // Current image index (resets to 0 on cold boot)
RTC_DATA_ATTR uint32_t g_refresh_interval_min; // Initialized from board_config.h on cold boot
```

On a cold power-on (e.g., battery swap), these re-initialize from compile-time defaults in `board_config.h`.
