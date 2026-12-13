# InkFrame — System Architecture

InkFrame is a battery-powered 7.3" colour e-ink picture frame built on an **ESP32-S3** (13 exposed GPIOs, 4 MB flash, no PSRAM) driving a **Pimoroni Inky Impression 7.3" (2025 Spectra 6 / EL673)** display and reading pre-dithered `.ink` images from a **FAT32 microSD card** over a single shared SPI bus.

---

## 1. Design Goals & Constraints

- **Ultra-low power**: ESP32-S3 stays in deep sleep between refreshes, enters light sleep during the 15–25 s display refresh (`DRF`), and puts the EL673 controller into `DSLP` deep sleep between updates.
- **No PSRAM / No Wi-Fi / No Bluetooth**: Single-core 80 MHz (`CONFIG_FREERTOS_UNICORE=y`, `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_80=y`), keeping boot time fast and internal SRAM free for a 192 KB frame buffer.
- **Zero SD writes / zero flash wear**: The microSD card is treated as read-only; runtime playback state lives in `RTC_DATA_ATTR` (8 KB RTC slow memory).
- **Direct 3.3 V rail**: Display and microSD breakout run directly off the ESP32-S3 `3V3` rail (no external MOSFET load switch, no `VBAT` ADC).
- **13-pin GPIO budget**: All display signals (`GPIO8`–`GPIO13`), shared microSD (`GPIO3`, `GPIO7`), and two wake buttons (`GPIO2`, `GPIO4`) fit within the exposed pins, leaving `GPIO1`, `GPIO5`, and `GPIO6` spare.

---

## 2. System Overview

```mermaid
flowchart LR
    subgraph Host["Host Tooling (Python)"]
        Photos["Source Photos\n(JPG/PNG/HEIC)"] --> Conv["tools/ink_convert.py"]
        Pal["tools/palette.yaml\n(calibrate_palette.py)"] --> Conv
        Conv --> Files["/images/landscape/*.ink\n/images/portrait/*.ink\n(16 B hdr + 192 KB 4bpp)"]
    end

    Files -. "microSD (FAT32, RO)" .-> SD

    subgraph HW["InkFrame Hardware (ESP32-S3 + 3.3 V rail)"]
        MCU["ESP32-S3\n(80 MHz, 1 core, no PSRAM)"]
        SD["microSD Breakout\nCS=GPIO7, MISO=GPIO3"]
        EPD["Inky Impression 7.3\nEL673 (800x480 Spectra 6)\nCS=11, DC=10, RST=9, BUSY=8"]
        BTN["Buttons (EXT1 Active-Low)\nNext=GPIO2, Orient=GPIO4"]

        MCU <-- "Shared SPI2\nMOSI=12, SCLK=13" --> SD
        MCU -- "Shared SPI2\nMOSI=12, SCLK=13" --> EPD
        BTN -- "Wake / Input" --> MCU
    end
```

---

## 3. Firmware Module Architecture

```text
firmware/
├── components/
│   ├── spectra6/          # EL673 7.3" Spectra 6 SPI driver (owns SPI2 bus init)
│   └── sdcard/            # SDSPI + FATFS VFS mount wrapper (attaches to SPI2)
└── src/
    ├── board_config.h     # Pinout, SPI clocks, mount point, refresh interval
    ├── main.c             # Boot/wake orchestrator (stateless per wake)
    ├── storage.h / .c     # .ink scanner, header/CRC validator, shuffle picker, frame loader
    └── power.h / .c       # Wakeup classification, BUSY light-sleep hook, deep-sleep entry
```

### Module Responsibilities

| Module | Status | Responsibility |
| :--- | :---: | :--- |
| **`spectra6`** ([docs.md](../firmware/components/spectra6/docs.md)) | Implemented | Owns `SPI2_HOST` initialization (`SPI_DMA_CH_AUTO`, `max_transfer_sz = 4096`), hardware `CS` with `SPI_TRANS_CS_KEEP_ACTIVE`, 4,000-byte GDMA `DTM1` streaming (`spectra6_draw_frame`), refresh sequence (`PON` → `BTST2` → `DRF` → `POF` → `PSR`), early-exit `BUSY` wait, and `DSLP` (`0x07` + `0xA5`). |
| **`sdcard`** ([docs.md](../firmware/components/sdcard/docs.md)) | Implemented | Attaches to the already-initialized `SPI2_HOST` via `esp_vfs_fat_sdspi_mount()` at `/sdcard` (read-only usage) and unmounts cleanly via `sdcard_deinit()`. |
| **`storage`** (`firmware/src/storage.{h,c}`) | Implemented | Scans the active orientation folder (`/sdcard/images/landscape/` or `/sdcard/images/portrait/`, skipping dotfiles `.*`) using `readdir()` only, selects the next image via shuffle-without-repeats, validates the chosen file's 16-byte `INK6` header (and CRC32 if non-zero), and reads its 192,000-byte payload into a `MALLOC_CAP_DMA` SRAM buffer. |
| **`power`** (`firmware/src/power.{h,c}`) | Implemented | Classifies wakeup source (`COLD_BOOT`, `TIMER`, `BTN_NEXT`, `BTN_ORIENT`), provides the `spectra6_wait_busy_cb_t` light-sleep callback on `EPD_BUSY` (`GPIO8`), configures GPIO holds (`EPD_CS`, `SD_CS`, `EPD_RST`), arms `EXT1` + timer wakeup, and enters deep sleep. |
| **`main.c`** (`firmware/src/main.c`) | Implemented | Coordinates a single wake cycle from boot through image display to deep sleep. |

---

## 4. Shared `SPI2` Bus & DMA Strategy

Because the 13-pin ESP32-S3 board shares `MOSI` (`GPIO12`) and `SCLK` (`GPIO13`) between the display and microSD card:

1. **Initialization order**:
   - `main.c` configures `PIN_SD_CS` (`GPIO7`) as an output driven **HIGH** before `spectra6_init()` so the microSD card stays deselected while the display initializes.
   - `spectra6_init()` calls `spi_bus_initialize(SPI2_HOST, ...)` with `miso_io_num = PIN_SD_MISO` (`GPIO3`) so MISO is routed for the SD card even though the display does not read MISO.
   - `sdcard_init()` attaches to `SPI2_HOST` using `PIN_SD_CS` (`GPIO7`).
2. **Per-device clocks**: ESP-IDF configures SPI clock speed per device (`EPD_SPI_CLOCK_HZ` = 2 MHz during bring-up / up to 10 MHz on short wiring; `SD_SPI_CLOCK_KHZ` = 10 MHz). No second SPI bus is needed.
3. **Load-then-burst transfer (no bus contention)**:
   - On a single shared bus, `fread()` from microSD cannot interleave while `EPD_CS` is held low for a `DTM1` burst.
   - Instead, `storage` allocates a **192,000-byte** `MALLOC_CAP_DMA` buffer in internal SRAM, reads the entire `.ink` payload from SD in one pass, closes the file, and unmounts the SD card (`sdcard_deinit()`) so the card drops immediately into standby.
   - `spectra6_draw_frame()` then acquires `SPI2_HOST` and streams the buffer in **48 × 4,000-byte** zero-copy GDMA chunks (`<= 4,092 B` single GDMA descriptor per transfer, well within ESP32-S3's 32 KB `SPI_LL_DMA_MAX_BIT_LEN`), holding hardware `CS` continuously low via `SPI_TRANS_CS_KEEP_ACTIVE`.

---

## 5. Wake-to-Sleep Execution Lifecycle

Every wake runs the same straight-line pipeline—there is no background event loop:

```mermaid
flowchart TD
    Wake["Wakeup\n(Power-On / Timer / BTN_NEXT / BTN_ORIENT)"] --> Classify["power: classify wakeup cause\nRelease deep-sleep GPIO holds"]
    Classify --> OrientCheck{"Wakeup ==\nBTN_ORIENT?"}
    OrientCheck -- "Yes" --> FlipOrient["Flip g_rtc.orientation\nReset shuffle_pos = 0"]
    OrientCheck -- "No" --> HoldSDCS["Drive SD_CS (GPIO7) HIGH"]
    FlipOrient --> HoldSDCS

    HoldSDCS --> InitEPD["spectra6_init()\n(init SPI2, reset EL673 out of DSLP,\nattach light-sleep BUSY callback)"]
    InitEPD --> MountSD["sdcard_init()\nMount /sdcard on shared SPI2"]
    MountSD --> SDOk{"SD mounted &\nvalid .ink found?"}

    SDOk -- "No" --> LogErr["Log warning\n(keep existing image on screen)"]
    SDOk -- "Yes" --> LoadBuf["storage: pick next shuffled .ink\nRead 192 KB payload into DMA SRAM\nClose file & sdcard_deinit()"]
    LoadBuf --> Draw["spectra6_draw_frame()\n48 x 4 KB GDMA DTM1 burst\nPON -> DRF (ESP32 light sleep on BUSY) -> POF"]
    Draw --> FreeBuf["free(frame_buf)\nAdvance g_rtc.shuffle_pos"]

    LogErr --> EPDDeep["spectra6_set_deepsleep()\n(CMD 0x07 + 0xA5)"]
    FreeBuf --> EPDDeep
    EPDDeep --> DeepSleep["power_enter_deep_sleep()\nHold EPD_CS=1, SD_CS=1, EPD_RST=1\nArm EXT1 (GPIO2, GPIO4) + Timer (3 min)\nesp_deep_sleep_start()"]
```

### Error & Edge-Case Behavior

- **SD card missing, mount failure, or zero valid `.ink` files**: Log a warning, leave the current e-ink image untouched, put the EL673 into `DSLP`, and return to deep sleep for the configured interval.
- **Corrupt `.ink` file** (bad magic/version/dimensions/size or non-zero CRC32 mismatch): Skip the chosen file and advance to the next shuffled candidate before falling back to keeping the current screen.
- **Empty or missing orientation folder**: If the active folder (`/sdcard/images/landscape/` or `/sdcard/images/portrait/`) is missing or has zero `.ink` files, fall back to the other orientation folder (and finally `/sdcard/images/` root if neither subfolder exists).

---

## 6. Image Selection & Persistent State (`RTC_DATA_ATTR`)

### SD Card Directory Layout

Orientation is indexed by directory so the ESP32 never has to open every file on the SD card just to check `ink_header_t.flags`:

```text
/sdcard/images/
├── landscape/
│   ├── 0001.ink
│   └── ...
└── portrait/
    ├── 0001.ink
    └── ...
```

- Directory scanning uses **`readdir()` only** (zero `fopen()` calls during scan), keeping wake time to a few milliseconds even with hundreds of images.
- Only the **single** selected `.ink` file is opened, header-validated, and loaded.
- `ink_header_t.flags` bit 0 remains in the `.ink` binary format as self-describing metadata.

### Runtime State (`RTC_DATA_ATTR`)

All mutable runtime state lives in ESP32-S3 RTC slow memory (~24 bytes out of 8 KB available), surviving deep sleep with zero flash writes:

```c
#define INKFRAME_RTC_MAGIC 0x494E4B36u /* "INK6" */

typedef struct {
    uint32_t magic;         /* Validated on wake; re-initialized on cold boot */
    uint32_t shuffle_seed;  /* Seed for bijective permutation */
    uint32_t shuffle_pos;   /* Current index in [0, last_count - 1] */
    uint32_t last_count;    /* Number of .ink files in active folder */
    uint8_t  orientation;   /* 0 = landscape, 1 = portrait */
} inkframe_rtc_state_t;
```

### Shuffle Without Repeats (O(1) RTC Memory)

To guarantee every image in the active folder is shown once before any repeat—without storing an array of filenames or visited bitsets in RTC RAM—`storage` uses a **cycle-walking bijective permutation** `perm(pos, N, seed)` over `[0, N - 1]` (e.g., a 4-round Feistel network on the smallest even bit width `>= N`):

1. Scan the active folder (`/sdcard/images/landscape/` or `/sdcard/images/portrait/`, with fallback) via `readdir()` and count `.ink` files (`N`, skipping `.*` dotfiles).
2. If `magic != INKFRAME_RTC_MAGIC`, `N != last_count`, or `shuffle_pos >= N`:
   - Pick a fresh `shuffle_seed = esp_random()`, set `shuffle_pos = 0`, and record `last_count = N`.
3. Compute `target_idx = perm(shuffle_pos, N, shuffle_seed)` and open only the `target_idx`-th `.ink` file, validating its 16-byte header and reading its 192,000-byte payload.
4. After a successful display refresh, increment `shuffle_pos`.

Properties:
- **Zero repeats** within a full pass of `N` images.
- **Constant ~20 bytes of RTC RAM** regardless of whether the SD card holds 5 or 5,000 images.
- **Resilient to SD edits**: Adding or removing photos changes `N`, cleanly starting a fresh shuffle cycle.

---

## 7. Power Management Architecture (`power.c`)

### Configuration

- **Refresh interval**: Compile-time `DEFAULT_REFRESH_INTERVAL_MIN` in `board_config.h` (**3 minutes** initially for testing; increase to e.g. 60+ minutes for long-term battery deployment).
- **Wakeup buttons**: Two active-low RTC GPIOs with internal RTC pull-ups (`ESP_EXT1_WAKEUP_ANY_LOW`):
  - `GPIO2` (`PIN_BTN_NEXT`): Advance to next shuffled image immediately.
  - `GPIO4` (`PIN_BTN_ORIENT`): Toggle `orientation` (`0 ↔ 1`), reset `shuffle_pos = 0`, and display a matching image immediately.
- **No VBAT ADC**: `GPIO1` is unused.

### Sleep States & Pin Holding

| Phase | ESP32-S3 State | EL673 Panel State | microSD State | Notes |
| :--- | :--- | :--- | :--- | :--- |
| **Load `.ink`** (~50 ms) | Active (80 MHz) | Initialized / Idle | Active read (10 MHz) | Reads 192 KB into SRAM, then `sdcard_deinit()` |
| **`DTM1` burst** (~0.16–0.77 s) | Active (80 MHz) | Receiving pixel RAM | Unmounted / Standby | `SD_CS=1`; 48 × 4 KB GDMA chunks |
| **`DRF` refresh** (~15–25 s) | **Light sleep** (~0.8 mA) | Boosters active | Standby | Wake on `EPD_BUSY` (`GPIO8`) rising/high level or `busy_timeout_ms` timeout |
| **Idle** (3 min / 60 min) | **Deep sleep** (~10–50 µA) | **`DSLP`** (`0x07` + `0xA5`) | Standby | `EPD_CS=1`, `SD_CS=1`, `EPD_RST=1` held via `gpio_hold_en()` |

> **Important `EPD_RST` detail:** The EL673 exits `DSLP` when `RST` (`GPIO9`) is pulled **LOW**. Hold `GPIO9` **HIGH** during ESP32-S3 deep sleep so the display stays in `DSLP`; on the next wake, `spectra6_init()`'s hardware reset pulse wakes the controller cleanly.

### Required `spectra6` Additions for Full Power Mode

1. **Early exit in `spectra6_wait_busy()`**: Return `ESP_OK` as soon as `BUSY` transitions `0 → 1` (after confirming a busy assertion or short settle window) instead of always waiting the full 40 s timeout.
2. **Light-sleep `wait_busy_cb`**: Wire `epd_cfg.wait_busy_cb = power_wait_busy_light_sleep` using `gpio_wakeup_enable(busy_gpio, GPIO_INTR_HIGH_LEVEL)` + `esp_sleep_enable_timer_wakeup(timeout_ms * 1000ULL)` + `esp_light_sleep_start()`.
3. **Implement `spectra6_set_deepsleep(spectra6_t *spectra)`**: Send `EL673_REG_DSLP` (`0x07`) with check code `0xA5` and set `spectra->deep_sleeping = true`.

---

## 8. Internal SRAM Budget (No PSRAM)

ESP32-S3 provides 512 KB internal SRAM (~300–350 KB available to application heap with Wi-Fi/BT disabled and single-core FreeRTOS):

| Allocation | Size | Lifetime |
| :--- | :---: | :--- |
| FreeRTOS + ESP-IDF + FATFS + SPI drivers | ~90–110 KB | Permanent |
| `spectra6` static `DMA_ATTR` fallback chunk buffer | 4,000 B | Permanent |
| `.ink` frame buffer (`heap_caps_malloc(192000, MALLOC_CAP_DMA)`) | 192,000 B | Allocated after SD mount; freed right after `spectra6_draw_frame()` |
| **Remaining headroom** | **~100–150 KB** | Stack, directory scan buffers, FatFS file buffers |

---

## 9. GPIO Allocation Reference

| GPIO | Signal | Role | Deep-Sleep State |
| :---: | :--- | :--- | :--- |
| `GPIO1` | *(unused)* | Spare | — |
| `GPIO2` | `PIN_BTN_NEXT` | Next image (active-low) | `EXT1` wakeup, RTC pull-up |
| `GPIO3` | `PIN_SD_MISO` | Shared `SPI2` MISO | Input (high-Z when `SD_CS=1`) |
| `GPIO4` | `PIN_BTN_ORIENT` | Toggle orientation (active-low) | `EXT1` wakeup, RTC pull-up |
| `GPIO5` | *(unused)* | Spare | — |
| `GPIO6` | *(unused)* | Spare | — |
| `GPIO7` | `PIN_SD_CS` | microSD chip select | Output HIGH (`gpio_hold_en`) |
| `GPIO8` | `PIN_EPD_BUSY` | Display busy (active-low, RTC) | Input (light-sleep wakeup during `DRF`) |
| `GPIO9` | `PIN_EPD_RST` | Display reset (active-low) | Output HIGH (`gpio_hold_en`, keeps `DSLP`) |
| `GPIO10` | `PIN_EPD_DC` | Display data/command | Output LOW |
| `GPIO11` | `PIN_EPD_CS` | Display chip select | Output HIGH (`gpio_hold_en`) |
| `GPIO12` | `PIN_EPD_MOSI` / `SD_MOSI` | Shared `SPI2` MOSI | Idle |
| `GPIO13` | `PIN_EPD_SCLK` / `SD_SCLK` | Shared `SPI2` SCLK | Idle |

---

## 10. Implementation Status

1. **`spectra6` power features** *(Implemented)*: Early return in `spectra6_wait_busy()` once `BUSY` goes high; `spectra6_set_deepsleep(spectra6_t *spectra)` sends `DSLP` (`0x07` + `0xA5`).
2. **`storage.{h,c}`** *(Implemented)*: `readdir()`-only folder scanner (`/sdcard/images/landscape/` and `/sdcard/images/portrait/` with fallback), cycle-walking shuffle permutation, `ink_header_t` + optional CRC32 validator, and 192 KB `MALLOC_CAP_DMA` loader.
3. **`power.{h,c}`** *(Implemented)*: Wakeup cause decoder, `power_wait_busy_light_sleep()` callback on `GPIO8`, GPIO hold + `EXT1` + timer deep sleep (`DEFAULT_REFRESH_INTERVAL_MIN = 3`).
4. **End-to-end flow in `main.c`** *(Implemented)*: Full wake → load → display → deep-sleep lifecycle (set `INKFRAME_RUN_CALIBRATION` to `1` in `board_config.h` to run `spectra6_callibrate()`).
5. **Portrait conversion in `tools/ink_convert.py`** *(Implemented)*: Auto-detects landscape vs. portrait after EXIF transpose, rotates portrait images 90° into native `800×480` scanline order, sets `flags` bit 0, and outputs into `landscape/` and `portrait/` subfolders.
