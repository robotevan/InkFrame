---
name: C Init Pattern
description: Follow the 3-step C initialization block structure (1. populate config/helper struct, 2. call init API, 3. verify rc). Use when writing or editing C initialization functions.
---

# C Initialization Pattern

When initializing subsystems, peripherals, or drivers in C, structure each initialization step as a self-contained, commented block following these 3 steps in order:

1. **Populate config / helper variables** for that specific init call right above it (all variables are still declared and zero-initialized at the top of the function).
2. **Call the init API**, capturing the return code in `rc`.
3. **Verify `rc`** immediately (handle error / clean up and return `rc` on failure), followed by any post-init setup for that resource.

Keep each resource's config setup grouped with its own init call rather than populating all config structs up front.

### Example

```c
esp_err_t
example_init(example_t *dev, const example_config_t *config)
{
    esp_err_t rc = ESP_OK;
    gpio_config_t out_cfg = {0};
    spi_bus_config_t bus_config = {0};

    if (dev == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* initialize gpio output */
    out_cfg.pin_bit_mask = (1ULL << config->rst_gpio);
    out_cfg.mode         = GPIO_MODE_OUTPUT;
    out_cfg.pull_up_en   = GPIO_PULLUP_DISABLE;
    out_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    out_cfg.intr_type    = GPIO_INTR_DISABLE;

    rc = gpio_config(&out_cfg);
    if (rc != ESP_OK) {
        return rc;
    }

    /* initialize spi bus */
    bus_config.mosi_io_num     = config->mosi_gpio;
    bus_config.miso_io_num     = GPIO_NUM_NC;
    bus_config.sclk_io_num     = config->sclk_gpio;
    bus_config.quadwp_io_num   = GPIO_NUM_NC;
    bus_config.quadhd_io_num   = GPIO_NUM_NC;
    bus_config.max_transfer_sz = 4096;

    rc = spi_bus_initialize(config->spi_host,
                            &bus_config,
                            SPI_DMA_CH_AUTO);
    if (rc != ESP_OK) {
        return rc;
    }

    return rc;
}
```
