# yoto-touch — build helpers wrapping ESP-IDF (ESP32-P4 / CrowPanel Advanced 9")
# Usage:
#   make              # build only
#   make flash        # build + upload
#   make monitor      # serial monitor
#   make fm           # build + upload + monitor (the common workflow)
#   make menuconfig   # IDF configuration menu
#   make clean        # clean build artifacts
#
# Requires ESP-IDF v5.5+ at ~/esp/esp-idf (run install.sh esp32p4 once).
# Override PORT if the board enumerates elsewhere: make flash PORT=/dev/cu.usbmodemXXXX

IDF_EXPORT := . $(HOME)/esp/esp-idf/export.sh >/dev/null 2>&1
DIR        := firmware
PORT       := /dev/cu.usbmodem01

.PHONY: build flash monitor fm menuconfig clean

build:
	cd $(DIR) && $(IDF_EXPORT) && idf.py build

flash:
	cd $(DIR) && $(IDF_EXPORT) && idf.py -p $(PORT) flash

monitor:
	cd $(DIR) && $(IDF_EXPORT) && idf.py -p $(PORT) monitor

fm:
	cd $(DIR) && $(IDF_EXPORT) && idf.py -p $(PORT) flash monitor

menuconfig:
	cd $(DIR) && $(IDF_EXPORT) && idf.py menuconfig

clean:
	cd $(DIR) && $(IDF_EXPORT) && idf.py fullclean
