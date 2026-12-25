.PHONY: build test test-cli test-heltec test-make firmware

build: sio-tools

test: test-heltec test-make

test-make:
	sh tests/make.sh

ifeq ($(shell uname -s),Darwin)
test: test-cli

sio-tools: src/main.c src/macos.c src/dragon.h Makefile
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) src/main.c src/macos.c \
		-framework IOKit -framework CoreFoundation -o $@

test-cli: sio-tools
	sh tests/cli.sh ./sio-tools

ifeq ($(shell command -v arduino-cli),)
ARDUINO_CLI ?= /Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli
endif
else
.PHONY: sio-tools
sio-tools test-cli:
	@echo 'The Dragon CLI requires macOS. Use make test-heltec for the portable tests.' >&2
	@exit 1
endif

test-heltec: build/test-heltec
	./build/test-heltec

build/test-heltec: tests/heltec.cpp firmware/heltec_sio/inspect.cpp \
		firmware/heltec_sio/inspect.h firmware/heltec_sio/pad.h \
		firmware/heltec_sio/spi_clock.h Makefile
	mkdir -p build
	$(CXX) -std=c++17 -Wall -Wextra -Werror $(CXXFLAGS) \
		tests/heltec.cpp firmware/heltec_sio/inspect.cpp -o $@

ARDUINO_CLI ?= arduino-cli
firmware:
	"$(ARDUINO_CLI)" compile --fqbn esp32:esp32:heltec_wifi_lora_32_V3 \
		--warnings all --build-path build/heltec_sio firmware/heltec_sio
