# DIY caption glasses: starter code

Starter code for the bench prototype: a Seeed XIAO nRF52840 drives a small
OLED and receives live captions over Bluetooth LE from a laptop that does the
speech-to-text offline.

```
[Laptop mic] -> Vosk speech-to-text -> BLE (Nordic UART) -> [XIAO nRF52840] -> [SSD1306 OLED]
```

| Folder | What it is |
|---|---|
| `firmware/caption_glasses/` | Arduino sketch for the glasses |
| `firmware/test/` | Computer-side tests for the caption layout code |
| `host/transcribe.py` | Laptop script: microphone -> captions -> glasses |

## 1. Wiring (bench)

| OLED pin | XIAO nRF52840 pin |
|---|---|
| VCC | 3V3 |
| GND | GND |
| SDA | D4 |
| SCL | D5 |

For battery power, solder a protected 3.7 V LiPo to the **BAT+ / BAT-** pads
on the underside of the XIAO, with a slide switch in the + lead. The XIAO
charges the battery from USB-C.

## 2. Flash the firmware

1. Install the Arduino IDE.
2. **File > Preferences > Additional boards manager URLs**, add:
   `https://files.seeedstudio.com/arduino/package_seeeduino_boards_index.json`
3. **Boards Manager**: install **Seeed nRF52 Boards**. Don't install
   *Seeed nRF52 mbed-enabled Boards*: the sketch needs the Bluefruit library
   that only the first one includes.
4. **Library Manager**: install **U8g2** (by olikraus).
5. Open `firmware/caption_glasses/caption_glasses.ino`, pick
   **Seeed XIAO nRF52840 Sense** (or plain XIAO nRF52840), and upload.

The OLED should show `Waiting for phone...`, then turn itself off after 8 s.

Settings at the top of the sketch:

| Setting | Default | Notes |
|---|---|---|
| `MIRROR_DISPLAY` | `0` | Set to `1` once the OLED is viewed through the beam splitter. |
| `CAPTION_FONT`, `COLS`, `LINES` | 6x10 font, 21 x 6 | The comment above them gives a larger 18 x 4 option. |
| `DEFAULT_CONTRAST` | `40` | Lower is dimmer and uses less battery. |
| `IDLE_OFF_MS` | `8000` | Screen turns off after this much quiet. |

**Quick test without the laptop:** install *nRF Connect* or *Bluefruit
Connect* on your phone, connect to `CaptionGlasses`, open the UART, and send
`F:hello world` followed by a newline.

## 3. Run live captions from a laptop

Needs Python 3.9+ and a computer with Bluetooth.

```bash
cd smart-glasses/host
python -m venv venv
```

```bash
source venv/bin/activate   # Windows: venv\Scripts\activate
```

```bash
pip install -r requirements.txt
```

Try it in stages:

```bash
python transcribe.py --dry-run
```

This shows captions in the terminal only, to check the microphone and speech
model. The first run downloads a ~40 MB English model.

```bash
python transcribe.py --type
```

This sends lines you type to the glasses, to check Bluetooth and the display.

```bash
python transcribe.py
```

This is the full live-caption mode. Useful options: `--list-mics` and `--mic N`
to pick a microphone, `--contrast 0-255`, `--model PATH` for a different
[Vosk model](https://alphacephei.com/vosk/models) (the larger English models
are more accurate but slower).

## Message protocol

The host writes newline-terminated ASCII lines to the Nordic UART RX
characteristic (`6e400002-b5a3-f393-e0a9-e50e24dcca9e`). Lines can be split
across BLE packets; the glasses buffer until `\n`.

| Message | Meaning |
|---|---|
| `P:<text>` | In-progress text. Replaces the previous in-progress text. |
| `F:<text>` | Finished text. Added to the caption history; in-progress text cleared. |
| `C` | Clear the screen and history. |
| `B:<0-255>` | Display brightness. |
| `S` | Glasses reply on the TX characteristic: `BAT:3.92V 68% CONTRAST:40`. |

Captions are word-wrapped and bottom-aligned, so the newest words are always
on the last line. Non-ASCII characters show as `?` (the laptop script converts
them to plain ASCII first). The glasses also expose the standard BLE
Battery Service, so phones show their charge level.

A phone app (the next step) only needs to speak this same protocol.

## Measuring power

Put an INA219 module (or a multimeter on its mA range) between the battery
and BAT+, and log the average current for a few minutes in each state:
display off and connected, showing captions, and advertising with nothing
connected. Divide your battery's mAh by the average mA for the runtime.

Further power savings, not in this starter version:
- Put the XIAO's on-board QSPI flash into deep power-down.
- Check the nRF52840's DC/DC regulator is enabled.
- Lower `DEFAULT_CONTRAST` and `IDLE_OFF_MS`.

## Tests

```bash
cd smart-glasses/firmware/test
g++ -std=c++11 -Wall -I../caption_glasses test_captions.cpp -o test_captions && ./test_captions
```

## Not yet tested on hardware

The layout code passes its tests and the laptop script's Bluetooth framing was
checked against a simulated device, but the sketch hasn't been compiled for
the XIAO or run on a real board and OLED yet. Expect small fixes on first
flash.
