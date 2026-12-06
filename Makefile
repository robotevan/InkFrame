SHELL := /usr/bin/env bash

IDF_PATH ?= $(HOME)/esp/esp-idf
QEMU_BIN := $(firstword $(wildcard $(HOME)/.espressif/tools/qemu-xtensa/*/qemu/bin))
VENV     ?= .venv
PORT     ?=

IDF_ENV  = source "$(IDF_PATH)/export.sh" >/dev/null
ifneq ($(QEMU_BIN),)
IDF_ENV += && export PATH="$(QEMU_BIN):$$PATH"
endif

PORT_ARG := $(if $(PORT),-p $(PORT),)

.PHONY: help setup build reconfigure qemu qemu-monitor flash menuconfig clean test

help: ## Show available targets
	@grep -E '^[a-zA-Z_-]+:.*?## ' $(MAKEFILE_LIST) | \
		awk 'BEGIN {FS = ":.*?## "}; {printf "  \033[36m%-16s\033[0m %s\n", $$1, $$2}'

setup: ## Bootstrap ESP-IDF (esp32s3), QEMU, and Python venv (macOS/Linux)
	@./scripts/setup.sh

build: ## Build ESP32-S3 firmware
	@$(IDF_ENV) && cd firmware && idf.py build

reconfigure: ## Refresh compile_commands.json for Neovim clangd
	@$(IDF_ENV) && cd firmware && idf.py reconfigure

qemu: ## Build and run firmware in ESP32-S3 QEMU (Ctrl-A X to exit)
	@test -n "$(QEMU_BIN)" || { echo "qemu-xtensa not found; run 'make setup'"; exit 1; }
	@$(IDF_ENV) && cd firmware && idf.py qemu

qemu-monitor: ## Run firmware in QEMU with ESP-IDF monitor (Ctrl-] to exit)
	@test -n "$(QEMU_BIN)" || { echo "qemu-xtensa not found; run 'make setup'"; exit 1; }
	@$(IDF_ENV) && cd firmware && idf.py qemu monitor

flash: ## Flash and open serial monitor (optional: PORT=/dev/cu.usbmodem...)
	@$(IDF_ENV) && cd firmware && idf.py $(PORT_ARG) flash monitor

menuconfig: ## Open ESP-IDF menuconfig
	@$(IDF_ENV) && cd firmware && idf.py menuconfig

clean: ## Full clean of firmware build artifacts
	@$(IDF_ENV) && cd firmware && idf.py fullclean

test: ## Run Python converter unit tests
	@$(VENV)/bin/pytest tools/ -v
