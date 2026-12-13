# `sdcard` Component — API Documentation

ESP-IDF microSD card wrapper over SDSPI and FATFS VFS (`esp_vfs_fat_sdspi_mount`).

Designed to share an already-initialized SPI bus (such as `SPI2_HOST` initialized by [`spectra6_init()`](../spectra6/docs.md#spectra6_init)). The component only requires its own chip-select GPIO (`cs_gpio`); once mounted, files are accessed through standard POSIX / C stdio APIs (`fopen`, `fread`, `opendir`, etc.) under the configured mount point.

---

## CMake Integration

Add `sdcard` to your component's `REQUIRES` list in `CMakeLists.txt`:

```cmake
idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES spectra6 sdcard
)
```

Then include the header:

```c
#include "sdcard.h"
```

---

## Constants

| Macro | Value | Description |
| :--- | :---: | :--- |
| `SDCARD_DEFAULT_FREQ_KHZ` | `10000` | Default SDSPI clock in kHz (10 MHz) when `max_freq_khz <= 0` |
| `SDCARD_DEFAULT_MAX_FILES` | `5` | Default maximum concurrently open files when `max_files <= 0` |
| `SDCARD_MOUNT_POINT_MAX` | `16` | Maximum mount-point buffer size in bytes (including NUL terminator) |

---

## Types

### `sdcard_config_t`

Configuration passed to `sdcard_init()`:

| Field | Type | Description |
| :--- | :--- | :--- |
| `spi_host` | `spi_host_device_t` | Already-initialized SPI host (e.g. `SPI2_HOST`) |
| `cs_gpio` | `gpio_num_t` | Dedicated microSD chip-select GPIO (active-low) |
| `mount_point` | `const char *` | VFS mount path (e.g. `"/sdcard"`), 1 to `SDCARD_MOUNT_POINT_MAX - 1` chars |
| `max_freq_khz` | `int` | Maximum SPI frequency in kHz (`0` uses `SDCARD_DEFAULT_FREQ_KHZ`) |
| `max_files` | `int` | Maximum simultaneously open files (`0` uses `SDCARD_DEFAULT_MAX_FILES`) |
| `format_if_mount_failed` | `bool` | If `true`, format the card as FAT when mounting fails (`false` recommended for read-only media) |

### `sdcard_t`

Caller-allocated handle populated by `sdcard_init()`. Zero-initialize before passing to `sdcard_init()` and inspect state via `sdcard_is_mounted()` and `sdcard_get_card()`.

---

## API Reference

### `sdcard_init`

```c
esp_err_t sdcard_init(sdcard_t *sdcard, const sdcard_config_t *config);
```

Attaches the microSD card to `config->spi_host` using `config->cs_gpio`, mounts its FAT filesystem at `config->mount_point`, and logs the card's CID product name and capacity in MB.

- **Precondition**: `config->spi_host` must already be initialized via `spi_bus_initialize()` with a valid `miso_io_num` (e.g. by calling `spectra6_init()` first).
- **Returns**:
  - `ESP_OK` on success.
  - `ESP_ERR_INVALID_ARG` if `sdcard`, `config`, or `config->mount_point` is `NULL`, or if `mount_point` is empty or `>= SDCARD_MOUNT_POINT_MAX` bytes.
  - `ESP_ERR_INVALID_STATE` if `sdcard` is already mounted.
  - Underlying error from `esp_vfs_fat_sdspi_mount()` (e.g. `ESP_ERR_TIMEOUT` if no card responds, `ESP_FAIL` if the filesystem cannot be mounted).

### `sdcard_deinit`

```c
esp_err_t sdcard_deinit(sdcard_t *sdcard);
```

Unmounts the FAT filesystem via `esp_vfs_fat_sdcard_unmount()` and resets the `sdcard_t` handle. Calling `sdcard_deinit()` on an unmounted handle is a safe no-op returning `ESP_OK`.

- **Returns**: `ESP_OK`, `ESP_ERR_INVALID_ARG` if `sdcard` is `NULL`, or the underlying unmount error.

### `sdcard_is_mounted`

```c
bool sdcard_is_mounted(const sdcard_t *sdcard);
```

Returns `true` if `sdcard` is non-`NULL` and currently mounted, `false` otherwise.

### `sdcard_get_card`

```c
const sdmmc_card_t *sdcard_get_card(const sdcard_t *sdcard);
```

Returns a read-only pointer to the underlying ESP-IDF `sdmmc_card_t` descriptor (for accessing `cid`, `csd`, capacity, sector size, etc.), or `NULL` if `sdcard` is `NULL` or not mounted.

---

## Shared SPI Bus Notes

- `sdcard_init()` does **not** call `spi_bus_initialize()`. Initialize the bus first (for example via `spectra6_init()` with `miso_gpio = PIN_SD_MISO`).
- Avoid issuing SD reads while the EPD is streaming a `DTM1` burst—the display driver holds the SPI bus for the full burst (~155 ms at 10 MHz), causing concurrent SD transactions to block until the burst completes.

---

## Usage Example

```c
#include <stdio.h>
#include "board_config.h"
#include "esp_log.h"
#include "sdcard.h"

static const char *TAG = "app";

void read_sample_file(void)
{
    esp_err_t rc = ESP_OK;
    sdcard_config_t sd_cfg = {0};
    sdcard_t sd = {0};
    const sdmmc_card_t *card = NULL;
    FILE *fp = NULL;
    uint8_t header[16] = {0};
    size_t nread = 0;

    /* Assumes SPI2_HOST was already initialized (e.g. by spectra6_init) */
    sd_cfg.spi_host               = SD_SPI_HOST;
    sd_cfg.cs_gpio                = PIN_SD_CS;
    sd_cfg.mount_point            = SD_MOUNT_POINT;
    sd_cfg.max_freq_khz           = SD_SPI_CLOCK_KHZ;
    sd_cfg.max_files              = SDCARD_DEFAULT_MAX_FILES;
    sd_cfg.format_if_mount_failed = false;

    rc = sdcard_init(&sd, &sd_cfg);
    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "microSD mount failed: %s", esp_err_to_name(rc));
        return;
    }

    if (sdcard_is_mounted(&sd)) {
        card = sdcard_get_card(&sd);
        if (card != NULL) {
            ESP_LOGI(TAG, "Card: %.8s, sector size: %u B",
                     card->cid.name, (unsigned)card->csd.sector_size);
        }

        fp = fopen(SD_MOUNT_POINT "/landscape/0001.ink", "rb");
        if (fp != NULL) {
            nread = fread(header, 1, sizeof(header), fp);
            ESP_LOGI(TAG, "Read %u header bytes", (unsigned)nread);
            fclose(fp);
        }
    }

    sdcard_deinit(&sd);
}
```
