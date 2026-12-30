# Desk Buddy commands. Run from this folder.
#   make libs               install the ESP32 core and the libraries (once)
#   make flash              compile and upload over USB
#   make monitor            open the serial console (Ctrl+C to exit)
#   make ota PASS=yourpassword [HOST=esp32s3.local]    update over your home Wi-Fi
#   make voice-server       run the voice server on this computer
#   make voice-pair SERVER=address     tell the board (on USB) which voice server to use
#   make voice-deploy SERVER=user@host install the voice server on your own server (Docker)
#   make test               test the voice server code

PORT ?= $(firstword $(wildcard /dev/cu.usbmodem* /dev/cu.usbserial* /dev/cu.wchusbserial* /dev/ttyACM* /dev/ttyUSB*))
FQBN ?= esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB,UploadSpeed=115200
HOST ?= esp32s3.local
PASS ?=
OUT   = build/firmware
PY    = voice/.venv/bin/python

.PHONY: libs build flash monitor ota test voice-server voice-pair voice-deploy

libs:
	arduino-cli core update-index --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
	arduino-cli core install esp32:esp32@4.0.0 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
	arduino-cli lib install "Adafruit GFX Library" "Adafruit SSD1306" "U8g2_for_Adafruit_GFX"

build:
	arduino-cli compile --fqbn $(FQBN) --output-dir $(OUT) firmware

flash: build
	arduino-cli upload --fqbn $(FQBN) -p $(PORT) --input-dir $(OUT) firmware

monitor:
	arduino-cli monitor -p $(PORT) -c baudrate=115200

ota: build
	curl --fail-with-body -u admin:$(PASS) -F "firmware=@$(OUT)/firmware.ino.bin" http://$(HOST)/update; echo

test: voice/.venv
	$(PY) -W ignore -m unittest discover -s voice

voice-server: voice/.venv voice/.env
	set -a; . voice/.env; set +a; $(PY) voice/assistant.py $(ARGS)

voice-pair: voice/.venv voice/.env
	$(PY) voice/pair.py $(PORT) $(SERVER)

voice-deploy: voice/.env
	sh voice/deploy.sh $(SERVER)

voice/.env:
	umask 077; echo "VOICE_KEY=$$(openssl rand -hex 32)" > voice/.env

voice/.venv:
	uv venv --python 3.13 voice/.venv
	uv pip install --python $(PY) -r voice/requirements.txt
