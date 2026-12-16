# yoto-touch — build helpers wrapping ESP-IDF (ESP32-P4 / CrowPanel Advanced 9")
# Usage:
#   make              # build only
#   make docker-build # build inside espressif/idf:release-v5.5 container
#   make test         # run host ASan/UBSan unit + UI tests
#   make emu          # build headless emulator binary
#   make screens      # render 1024x600 PNG screenshots to tools/emu/build/screens/
#   make web          # build firmware + screens + web/ flasher bundle
#   make serve-web    # serve web/ locally at http://localhost:8000 for Web Serial
#   make flash        # build + upload
#   make monitor      # serial monitor
#   make fm           # build + upload + monitor (the common workflow)
#   make menuconfig   # IDF configuration menu
#   make clean        # clean build artifacts
#
# Requires ESP-IDF v5.5+ at ~/esp/esp-idf (run install.sh esp32p4 once), or Docker.
# Override PORT if the board enumerates elsewhere: make flash PORT=/dev/cu.usbmodemXXXX

IDF_EXPORT := . $(HOME)/esp/esp-idf/export.sh >/dev/null 2>&1
DIR        := firmware
PORT       := /dev/cu.usbmodem01
IDF_IMAGE  := espressif/idf:release-v5.5

.PHONY: build docker-build test emu screens web serve-web flash monitor fm menuconfig clean

build:
	cd $(DIR) && $(IDF_EXPORT) && idf.py build

docker-build:
	docker run --rm -u $$(id -u):$$(id -g) -e HOME=/tmp -v "$$PWD:/project" -w /project/$(DIR) $(IDF_IMAGE) bash -c "unset IDF_TOOLS_PATH && idf.py set-target esp32p4 && idf.py build"

test:
	bash tools/emu/tests/run.sh

emu:
	bash tools/emu/build.sh

screens:
	bash tools/make_screens.sh

web:
	bash tools/build_web.sh

serve-web:
	@echo "Open http://localhost:8000 in desktop Chrome or Edge"
	python3 -m http.server 8000 -d web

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
