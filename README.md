# Desk Buddy

A small talking desk robot built around an ESP32-S3. Say **"Hey bro"** and ask something: it hears you, thinks with Claude, answers out loud, looks around, and has animated eyes.

![Desk Buddy's eyes](docs/eyes.gif)

- Listens for "Hey bro", then keeps the conversation going without it
- Speaks its answers and shows them on a tiny screen
- Turns its head: "look left", "look up", "nod", "wink"
- Speaks English. With an ElevenLabs key also Urdu, Hindi and Hinglish
- Wi-Fi setup from your phone, a web dashboard, and updates over Wi-Fi

## How it works

```
microphone -> ESP32-S3 -> Wi-Fi (encrypted) -> voice server -> Claude
speaker, screen, head <- ESP32-S3 <- Wi-Fi  <- voice server <- answer
```

The voice server is a Python program. It runs on your computer or on your own server, and turns speech into text itself.

## Parts

| Part | Notes |
|---|---|
| ESP32-S3 board, N16R8 (16 MB flash, 8 MB PSRAM) | Other sizes need changes in the `Makefile` |
| INMP441 microphone | I2S |
| MAX98357A amplifier and a small speaker | I2S |
| 0.91" OLED, SSD1306, 128x32 | I2C |
| 2 x SG90 servo and a pan-tilt bracket | The neck |
| 5 V supply for the servos | Not the board's 3.3 V pin |
| MPU6050 motion sensor | Optional: the eyes follow the tilt |
| Breadboard and jumper wires | |

## Wiring

Unplug the power before you change a wire.

| Part | Pin | Goes to |
|---|---|---|
| OLED | VCC / GND | 3V3 / GND |
| | SDA | GPIO 8 |
| | SCL (or SCK) | GPIO 9 |
| Microphone | VDD / GND | 3V3 / GND |
| | L/R | GND |
| | SCK | GPIO 12 |
| | WS | GPIO 13 |
| | SD | GPIO 14 |
| Amplifier | VIN / GND | 5V / GND |
| | BCLK | GPIO 5 |
| | LRC | GPIO 6 |
| | DIN | GPIO 7 |
| Servo, left/right | signal | GPIO 10 |
| Servo, up/down | signal | GPIO 11 |
| Both servos | red / brown | 5 V supply + / - |
| MPU6050 (optional) | VCC / GND, SDA, SCL | 3V3 / GND, GPIO 8, GPIO 9 |

- **Join all grounds**: the minus of the servo supply must also go to the board's GND. Without this the servos do not move.
- The microphone and the screen take 3.3 V, never 5 V.
- The speaker goes only to the amplifier's + and -, never to GND.
- All pins are in [`firmware/config.h`](firmware/config.h).

## Setup

You need a Mac or Linux computer with [arduino-cli](https://arduino.github.io/arduino-cli/latest/installation/), [uv](https://docs.astral.sh/uv/getting-started/installation/) and [Claude Code](https://claude.com/claude-code), signed in (or an Anthropic API key).

**1. Put the firmware on the board** (USB cable in the port marked COM or UART):

```
make libs
make flash
```

If the port is not found, add it yourself: `make flash PORT=/dev/...`

**2. Connect it to Wi-Fi.** The LED blinks blue. On your phone, join the network `ESP32-Setup-XXXX` with the password `esp32setup`. A page opens (or go to http://192.168.4.1). Pick your Wi-Fi, choose a portal password, and save. The board needs 2.4 GHz Wi-Fi.

**3. Start the voice server** on the same network:

```
make voice-server
```

The first start creates a secret key in `voice/.env` and downloads the speech models (about 550 MB).

**4. Tell the board where the server is.** In a second terminal, with the board still on USB:

```
make voice-pair SERVER=192.168.1.20
```

Use your computer's own IP address. Allow incoming connections on port 8770 if your firewall asks.

**5. Say "Hey bro, look left".**

### Run it without your computer

With a server of your own (Docker, 2 CPU cores, 2 GB memory, 4 GB disk):

1. Run `claude setup-token` and put the token in `voice/.env` as `CLAUDE_CODE_OAUTH_TOKEN=...`, or use `ANTHROPIC_API_KEY=...`.
2. Run `make voice-deploy SERVER=user@your-server` and open TCP port 8770 in its firewall.
3. Run `make voice-pair SERVER=your-server-address`.

## What to say

| Say or do | Result |
|---|---|
| "Hey bro" and a question | It answers. For 30 seconds you can go on without "Hey bro" |
| "Look left / right / up / down / straight" | It turns its head |
| "Nod", "Wink" | Small skills |
| "Wake up bro" | Head down, up and back to the center |
| "Speak Urdu", "Speak Hindi", "Speak Hinglish", "Speak English" | Changes the language (needs ElevenLabs) |
| "Go to sleep" | Ends the conversation |
| Hold BOOT while you speak | Asks without "Hey bro" |
| Tap BOOT twice, then hold 5 seconds | Factory reset |

## Make it yours

- **Character:** edit [`voice/persona.md`](voice/persona.md).
- **Voice and languages:** put an ElevenLabs key and voice ID in `voice/.env`. All options are in [`voice/.env.example`](voice/.env.example).
- **New skill:** add its moves to [`firmware/skills.cpp`](firmware/skills.cpp) and its phrases to [`voice/skills.json`](voice/skills.json). `nod` is a good example to copy.
- **Update over Wi-Fi:** `make ota PASS=your-portal-password`

## If something does not work

Run `make monitor`, or open the Console tab at http://esp32s3.local, and type:

| Problem | Command |
|---|---|
| Screen stays dark | `oled check` |
| It does not hear you | `mic check` |
| No sound | `speaker check`, `speaker volume 70` |
| Head does not move | `servo check`. If the pulses are right, check the servo's 5 V and the shared GND |
| Head turns the wrong way | Swap the angles in the `look` command in `firmware/app.cpp` |
| Restarts or crashes | `diag`. Restarts while the head moves usually mean weak power |
| Anything else | `status`, `help` |

## Privacy and safety

- While it is on, the board sends all sound it hears to **your** voice server. Type `mic off` in the console to stop that until the next restart.
- In English, speech becomes text on your server, and only your questions go to Claude. In the other languages, your speech goes to ElevenLabs. With an ElevenLabs key, the answers go there too.
- Claude and ElevenLabs may cost money, depending on your plan.
- Never share `voice/.env`. Never publish a flash dump of your board: it contains your Wi-Fi password.
- The web dashboard uses plain HTTP. Use it at home and do not open it to the internet.

## Credits

Emoji pictures: GNU Unifont (SIL Open Font License 1.1). Speech: Parakeet through sherpa-onnx, faster-whisper, and Piper.
