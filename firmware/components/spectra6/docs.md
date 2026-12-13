# `spectra6` Component — API Documentation

ESP-IDF driver for the **7.3" E Ink Spectra 6** (`EL673` / `GDEP073E01`, 800×480, 6-colour, 4 bpp) display used on the Pimoroni Inky Impression 7.3" (2025 Edition).

The driver owns SPI bus initialization (`spi_bus_initialize()`) and can share its SPI bus with another peripheral (such as the [`sdcard`](../sdcard/docs.md) component) by passing `miso_gpio` in `spectra6_config_t`.

---

## CMake Integration

Add `spectra6` to your component's `REQUIRES` list in `CMakeLists.txt`:

```cmake
idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES spectra6
)
```

Then include the header:

```c
#include "spectra6.h"
```

---

## Constants

| Macro | Value | Description |
| :--- | :---: | :--- |
| `SPECTRA6_WIDTH` | `800` | Panel width in pixels (`400` bytes per 4-bpp scanline) |
| `SPECTRA6_HEIGHT` | `480` | Panel height in pixels |
| `SPECTRA6_FRAME_BYTES` | `192000` | Full 4-bpp frame payload size (`400 × 480`) |
| `SPECTRA6_DMA_CHUNK_BYTES` | `4000` | SPI DMA transfer chunk size (10 scanlines; fits in one 4,092 B GDMA descriptor) |
| `SPECTRA6_MAX_COLOUR` | `6` | Number of native Spectra 6 colours |
| `SPECTRA6_DEFAULT_TIMEOUT_MS` | `40000` | Default `DRF` busy-wait timeout (40 s) when `busy_timeout_ms == 0` |

---

## Types

### `spectra6_colour_t`

Native 4-bit Spectra 6 pixel nibbles (packed 2 pixels per byte: `(left << 4) | (right & 0x0F)`). Nibble `0x4` is unused by the hardware palette.

| Value | Nibble | Colour |
| :--- | :---: | :--- |
| `SPECTRA6_BLACK` | `0x0` | Black |
| `SPECTRA6_WHITE` | `0x1` | White |
| `SPECTRA6_YELLOW` | `0x2` | Yellow |
| `SPECTRA6_RED` | `0x3` | Red |
| `SPECTRA6_BLUE` | `0x5` | Blue |
| `SPECTRA6_GREEN` | `0x6` | Green |

### `spectra6_wait_busy_cb_t`

```c
typedef esp_err_t (*spectra6_wait_busy_cb_t)(gpio_num_t busy_gpio,
                                             uint32_t timeout_ms,
                                             void *user_ctx);
```

Optional callback invoked whenever the driver waits on the active-low `BUSY` pin (for example, to enter ESP32 light sleep with GPIO wakeup during battery-powered refreshes). When `NULL`, the driver uses its built-in polling loop.

### `spectra6_config_t`

Configuration passed to `spectra6_init()`:

| Field | Type | Description |
| :--- | :--- | :--- |
| `spi_host` | `spi_host_device_t` | SPI host peripheral (e.g. `SPI2_HOST`) |
| `clock_speed_hz` | `int` | SPI clock frequency in Hz (e.g. `10 * 1000 * 1000`) |
| `mosi_gpio` | `gpio_num_t` | SPI MOSI GPIO |
| `miso_gpio` | `gpio_num_t` | Shared-bus SPI MISO GPIO, or `GPIO_NUM_NC` if unused |
| `sclk_gpio` | `gpio_num_t` | SPI SCLK GPIO |
| `cs_gpio` | `gpio_num_t` | Hardware SPI chip-select GPIO (active-low, held across command + data via `SPI_TRANS_CS_KEEP_ACTIVE`) |
| `dc_gpio` | `gpio_num_t` | Data (`1`) / Command (`0`) GPIO |
| `rst_gpio` | `gpio_num_t` | Hardware reset GPIO (active-low) |
| `busy_gpio` | `gpio_num_t` | Busy status input GPIO (active-low; configured with internal pull-up) |
| `busy_timeout_ms` | `uint32_t` | Refresh busy-wait timeout in ms (`0` uses `SPECTRA6_DEFAULT_TIMEOUT_MS`) |
| `border_colour` | `spectra6_colour_t` | Panel border colour written to the `CDI` (`0x50`) register |
| `wait_busy_cb` | `spectra6_wait_busy_cb_t` | Optional custom BUSY-wait hook (`NULL` = built-in wait) |
| `user_ctx` | `void *` | Opaque context pointer passed to `wait_busy_cb` |

### `spectra6_t`

Caller-allocated handle populated by `spectra6_init()`. Zero-initialize before passing to `spectra6_init()` and treat fields as read-only thereafter.

---

## API Reference

### `spectra6_init`

```c
esp_err_t spectra6_init(spectra6_t *spectra, const spectra6_config_t *config);
```

Initializes the display GPIOs, SPI bus, SPI device, and EL673 controller:

1. Configures `dc_gpio` and `rst_gpio` as outputs (`DC=0`, `RST=1`) and `busy_gpio` as an input with internal pull-up.
2. Calls `spi_bus_initialize()` on `config->spi_host` with `SPI_DMA_CH_AUTO` (`max_transfer_sz = 4096`) and attaches the panel in SPI mode 0 with hardware-managed `CS` (`spics_io_num = config->cs_gpio`).
3. Performs a hardware reset (`RST` low 30 ms, then high) and sends the full EL673 initialization sequence (`CMDH`, `PWR`, `PSR`, `BTST1`–`3`, `POFS`, `TCON`, `PLL`, `CDI`, `TRES`, `PWS`, `VDCS`).

- **Returns**: `ESP_OK` on success, `ESP_ERR_INVALID_ARG` if `spectra` or `config` is `NULL`, or the underlying ESP-IDF GPIO/SPI error code (cleans up allocated SPI resources on failure).

### `spectra6_draw_frame`

```c
esp_err_t spectra6_draw_frame(spectra6_t *spectra, const uint8_t *buf, size_t len);
```

Streams a raw 4-bpp packed pixel buffer (`len` bytes, normally `SPECTRA6_FRAME_BYTES` = `192000`) over `DTM1` (`0x10`) in `SPECTRA6_DMA_CHUNK_BYTES` (`4000`-byte) hardware SPI DMA chunks, then runs `spectra6_refresh()`.

If `buf` is 4-byte aligned and in DMA-capable internal SRAM (e.g. from `heap_caps_malloc(len, MALLOC_CAP_DMA)`), chunks are transmitted zero-copy; otherwise chunks are staged automatically through an internal `DMA_ATTR` buffer.

- **Returns**: `ESP_OK`, `ESP_ERR_INVALID_STATE` if `spectra` is `NULL` or uninitialized, `ESP_ERR_INVALID_ARG` if `buf` is `NULL` or `len == 0`, or the SPI transfer error.

### `spectra6_fill`

```c
esp_err_t spectra6_fill(spectra6_t *spectra, spectra6_colour_t colour);
```

Streams a solid 800×480 frame filled with `colour` over `DTM1` (`0x10`) and runs `spectra6_refresh()`.

- **Returns**: `ESP_OK`, `ESP_ERR_INVALID_STATE` if `spectra` is `NULL` or uninitialized, or the SPI transfer error.

### `spectra6_callibrate`

```c
esp_err_t spectra6_callibrate(spectra6_t *spectra);
```

Clears the panel to solid white (`spectra6_fill(..., SPECTRA6_WHITE)`), re-initializes the panel registers, and then streams a 6-band vertical calibration pattern (`BLACK`, `WHITE`, `YELLOW`, `RED`, `BLUE`, `GREEN`) across the 800×480 panel and runs `spectra6_refresh()`. Intended for colour calibration with `tools/calibrate_palette.py`.

- **Returns**: `ESP_OK`, `ESP_ERR_INVALID_STATE` if `spectra` is `NULL` or uninitialized, or the SPI transfer error.

### `spectra6_refresh`

```c
esp_err_t spectra6_refresh(spectra6_t *spectra);
```

Executes the EL673 refresh cycle on whatever frame data is currently loaded in panel RAM:

1. `PON` (`0x04`) → wait up to 300 ms on `BUSY`.
2. Update `BTST2` (`0x06`) with post-`PON` drive parameters.
3. `DRF` (`0x12`, full refresh) → wait up to `busy_timeout_ms` on `BUSY`.
4. `POF` (`0x02`) → wait up to 300 ms on `BUSY`.
5. Post-refresh `PSR` (`0x00`) → wait up to 300 ms on `BUSY`.

Called automatically by `spectra6_fill()` and `spectra6_callibrate()`.

- **Returns**: `ESP_OK`, `ESP_ERR_INVALID_STATE` if `spectra` is `NULL` or uninitialized, or the SPI / `wait_busy_cb` error.

### `spectra6_set_deepsleep`

```c
esp_err_t spectra6_set_deepsleep(spectra6_t *spectra);
```

Sends `DSLP` (`0x07`) with check code `0xA5` to place the EL673 controller into deep sleep (~1–5 µA). Calling it when already in deep sleep is a safe no-op returning `ESP_OK`. To wake the panel on the next boot, call `spectra6_init()` (its hardware reset pulse on `RST` wakes the EL673 out of `DSLP`).

- **Returns**: `ESP_OK`, `ESP_ERR_INVALID_STATE` if `spectra` is `NULL` or uninitialized, or the SPI error.

---

## Shared SPI Bus Notes

- `spectra6_init()` calls `spi_bus_initialize()`, so it **must be called before** attaching any other device (such as `sdcard_init()`) to the same `spi_host`.
- Pass the shared bus's MISO pin in `config->miso_gpio` even though the Spectra 6 panel itself does not use MISO; otherwise the SPI bus will be initialized without MISO enabled.
- During a `DTM1` frame transfer (~155 ms at 10 MHz), the driver holds the bus exclusively via `spi_device_acquire_bus()`. Other devices sharing the bus will block until the transfer finishes.

---

## Usage Example

```c
#include "board_config.h"
#include "esp_log.h"
#include "spectra6.h"

static const char *TAG = "app";

void app_main(void)
{
    esp_err_t rc = ESP_OK;
    spectra6_config_t epd_cfg = {0};
    spectra6_t epd = {0};

    epd_cfg.spi_host       = EPD_SPI_HOST;
    epd_cfg.clock_speed_hz = EPD_SPI_CLOCK_HZ;
    epd_cfg.mosi_gpio      = PIN_EPD_MOSI;
    epd_cfg.miso_gpio      = PIN_SD_MISO;   /* GPIO_NUM_NC if bus is not shared */
    epd_cfg.sclk_gpio      = PIN_EPD_SCLK;
    epd_cfg.cs_gpio        = PIN_EPD_CS;
    epd_cfg.dc_gpio        = PIN_EPD_DC;
    epd_cfg.rst_gpio       = PIN_EPD_RST;
    epd_cfg.busy_gpio      = PIN_EPD_BUSY;
    epd_cfg.border_colour  = SPECTRA6_WHITE;

    rc = spectra6_init(&epd, &epd_cfg);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "spectra6_init failed: %s", esp_err_to_name(rc));
        return;
    }

    /* Draw the 6-band calibration pattern */
    rc = spectra6_callibrate(&epd);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "spectra6_callibrate failed: %s", esp_err_to_name(rc));
        return;
    }

    /* Or clear the panel to solid white */
    rc = spectra6_fill(&epd, SPECTRA6_WHITE);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "spectra6_fill failed: %s", esp_err_to_name(rc));
        return;
    }
}
```
