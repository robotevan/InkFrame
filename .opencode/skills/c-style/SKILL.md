---
name: C Style
description: Follow C coding style rules, including declaring all local variables at the top of functions. Use when writing or editing any C source or header files.
---

# C Coding Style

## Variable Declarations

- Declare **all** local variables at the top of the function body (before any executable statements or guards).
- Zero-initialize variables/structs at declaration (`= {0}`, `= 0`, `= NULL`) when their values depend on runtime checks (such as `NULL` pointer checks on arguments), and populate their fields later in the function after validation.
- Do not introduce new variable declarations in the middle of a function body.

### Example

```c
esp_err_t
example_init(example_t *dev, const example_config_t *cfg)
{
    esp_err_t rc = ESP_OK;
    gpio_config_t out_cfg = {0};

    if (dev == NULL || cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    out_cfg.pin_bit_mask = (1ULL << cfg->rst_gpio);
    out_cfg.mode         = GPIO_MODE_OUTPUT;
    out_cfg.pull_up_en   = GPIO_PULLUP_DISABLE;
    out_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    out_cfg.intr_type    = GPIO_INTR_DISABLE;

    rc = gpio_config(&out_cfg);
    return rc;
}
```
