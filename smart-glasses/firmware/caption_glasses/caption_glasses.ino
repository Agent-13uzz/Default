// caption_glasses.ino - BLE caption display for DIY smart glasses.
//
// Board:  Seeed XIAO nRF52840 (Sense), "Seeed nRF52 Boards" core (NOT the
//         "mbed-enabled" one: this sketch uses the Bluefruit BLE library).
// Display: 0.96" SSD1306 128x64 I2C OLED. SDA -> D4, SCL -> D5, VCC -> 3V3.
// Library: U8g2 (Library Manager).
//
// The phone/laptop connects over the Nordic UART Service (NUS) and sends
// newline-terminated messages:
//   P:<text>   in-progress (partial) text, replaces the previous partial
//   F:<text>   finished text, added to the caption history
//   C          clear the screen and history
//   B:<0-255>  display brightness (contrast)
//   S          reply with status: battery voltage and settings
// See ../../README.md for the full protocol.

#include <bluefruit.h>
#include <U8g2lib.h>
#include <Wire.h>
#include "captions.h"

// ---- Settings ---------------------------------------------------------------

#define DEVICE_NAME "CaptionGlasses"

// 0 = normal text (bench testing), 1 = mirrored for the beam-splitter optics.
#define MIRROR_DISPLAY 0

// Font: 6x10 gives 21 columns x 6 lines. Larger, easier to read:
//   u8g2_font_7x13_tf, LINE_HEIGHT 14, COLS 18, LINES 4
#define CAPTION_FONT u8g2_font_6x10_tf
#define LINE_HEIGHT 10
#define COLS 21
#define LINES 6

#define DEFAULT_CONTRAST 40      // 0-255. Lower = dimmer and less battery.
#define IDLE_OFF_MS 8000         // turn the display off after this much quiet
#define MIN_REDRAW_MS 50         // at most ~20 redraws per second
#define BATTERY_UPDATE_MS 60000  // BLE Battery Service update period

// ---- Globals ----------------------------------------------------------------

#if MIRROR_DISPLAY
U8G2_SSD1306_128X64_NONAME_F_HW_I2C display(U8G2_MIRROR, U8X8_PIN_NONE);
#else
U8G2_SSD1306_128X64_NONAME_F_HW_I2C display(U8G2_R0, U8X8_PIN_NONE);
#endif

BLEUart bleuart;
BLEBas blebas;
BLEDis bledis;

CaptionState captions;
char rxLine[CAP_PARTIAL + 8];
int rxLen = 0;
bool rxOverflow = false;

bool displayOn = true;
bool dirty = true;
uint32_t lastActivityMs = 0;
uint32_t lastRedrawMs = 0;
uint32_t lastBatteryMs = 0;
uint8_t contrast = DEFAULT_CONTRAST;
const char* statusLine = nullptr;  // shown when there are no captions

// ---- Battery ----------------------------------------------------------------

float readBatteryVolts() {
#if defined(PIN_VBAT)
  analogReference(AR_INTERNAL_3_0);
  analogReadResolution(12);
  uint32_t sum = 0;
  for (int i = 0; i < 8; i++) sum += analogRead(PIN_VBAT);
  float adcVolts = (sum / 8.0f) * 3.0f / 4095.0f;
  analogReference(AR_DEFAULT);
  return adcVolts * (1510.0f / 510.0f);  // on-board 1M / 510k divider
#else
  return 0.0f;
#endif
}

// Rough LiPo state of charge from resting voltage.
uint8_t batteryPercent(float v) {
  if (v <= 0.1f) return 0;
  const float pts[][2] = {{4.20f, 100}, {4.05f, 85}, {3.95f, 70}, {3.85f, 55},
                          {3.78f, 40}, {3.72f, 25}, {3.65f, 12}, {3.50f, 3},
                          {3.30f, 0}};
  if (v >= pts[0][0]) return 100;
  for (int i = 1; i < 9; i++) {
    if (v >= pts[i][0]) {
      float t = (v - pts[i][0]) / (pts[i - 1][0] - pts[i][0]);
      return (uint8_t)(pts[i][1] + t * (pts[i - 1][1] - pts[i][1]));
    }
  }
  return 0;
}

// ---- Display ----------------------------------------------------------------

void wakeDisplay() {
  if (!displayOn) {
    display.setPowerSave(0);
    displayOn = true;
  }
  lastActivityMs = millis();
  dirty = true;
}

void redraw() {
  static char lines[CAP_MAX_LINES][CAP_MAX_COLS + 1];
  int n = captions.layout(COLS, LINES, lines);

  display.clearBuffer();
  display.setFont(CAPTION_FONT);
  if (n == 0 && statusLine) {
    display.drawStr(0, LINE_HEIGHT, statusLine);
  }
  // Bottom-align, so new text always appears on the last line.
  int top = LINES - n;
  for (int i = 0; i < n; i++) {
    display.drawStr(0, (top + i + 1) * LINE_HEIGHT - 2, lines[i]);
  }
  display.sendBuffer();
  dirty = false;
  lastRedrawMs = millis();
}

void showStatus(const char* text) {
  statusLine = text;
  wakeDisplay();
}

// ---- Protocol ---------------------------------------------------------------

void handleMessage(char* msg) {
  if (msg[0] == 'P' && msg[1] == ':') {
    captions.setPartial(msg + 2);
    wakeDisplay();
  } else if (msg[0] == 'F' && msg[1] == ':') {
    captions.commit(msg + 2);
    wakeDisplay();
  } else if (msg[0] == 'C' && msg[1] == '\0') {
    captions.clear();
    wakeDisplay();
  } else if (msg[0] == 'B' && msg[1] == ':') {
    int v = atoi(msg + 2);
    contrast = (uint8_t)constrain(v, 0, 255);
    display.setContrast(contrast);
    wakeDisplay();
  } else if (msg[0] == 'S' && msg[1] == '\0') {
    float v = readBatteryVolts();
    int cv = (int)(v * 100 + 0.5f);  // integer math: no float printf needed
    char reply[64];
    snprintf(reply, sizeof(reply), "BAT:%d.%02dV %u%% CONTRAST:%u\n",
             cv / 100, cv % 100, batteryPercent(v), contrast);
    bleuart.print(reply);
  }
}

void pollBle() {
  while (bleuart.available()) {
    int c = bleuart.read();
    if (c < 0) break;
    if (c == '\n') {
      rxLine[rxLen] = '\0';
      if (rxLen > 0 && rxLine[rxLen - 1] == '\r') rxLine[rxLen - 1] = '\0';
      if (!rxOverflow) handleMessage(rxLine);
      rxLen = 0;
      rxOverflow = false;
    } else if (rxLen < (int)sizeof(rxLine) - 1) {
      rxLine[rxLen++] = (char)c;
    } else {
      rxOverflow = true;  // drop over-long messages
    }
  }
}

// ---- BLE events -------------------------------------------------------------

void onConnect(uint16_t connHandle) {
  (void)connHandle;
  rxLen = 0;
  rxOverflow = false;
  showStatus("Connected");
}

void onDisconnect(uint16_t connHandle, uint8_t reason) {
  (void)connHandle;
  (void)reason;
  captions.clear();
  showStatus("Waiting for phone...");
}

void startAdvertising() {
  Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
  Bluefruit.Advertising.addTxPower();
  Bluefruit.Advertising.addService(bleuart);
  Bluefruit.ScanResponse.addName();
  Bluefruit.Advertising.restartOnDisconnect(true);
  // Fast (20 ms) for 30 s after boot/disconnect, then slow (1 s) to save power.
  Bluefruit.Advertising.setInterval(32, 1600);
  Bluefruit.Advertising.setFastTimeout(30);
  Bluefruit.Advertising.start(0);
}

// ---- Setup / loop -----------------------------------------------------------

void setup() {
  // On-board RGB LED is active-low: switch it off.
#if defined(LED_RED) && defined(LED_GREEN) && defined(LED_BLUE)
  pinMode(LED_RED, OUTPUT);   digitalWrite(LED_RED, HIGH);
  pinMode(LED_GREEN, OUTPUT); digitalWrite(LED_GREEN, HIGH);
  pinMode(LED_BLUE, OUTPUT);  digitalWrite(LED_BLUE, HIGH);
#endif
  // Seeed recommends keeping VBAT_ENABLE low so the battery-sense pin is
  // never exposed to the full battery voltage.
#if defined(VBAT_ENABLE)
  pinMode(VBAT_ENABLE, OUTPUT);
  digitalWrite(VBAT_ENABLE, LOW);
#endif

  display.setBusClock(400000);
  display.begin();
  display.setContrast(contrast);
  captions.clear();

  Bluefruit.autoConnLed(false);
  Bluefruit.configPrphBandwidth(BANDWIDTH_MAX);  // larger packets
  Bluefruit.begin();
  Bluefruit.setTxPower(0);
  Bluefruit.setName(DEVICE_NAME);
  // Ask for a 50-100 ms connection interval: low latency for text, low power.
  Bluefruit.Periph.setConnInterval(40, 80);
  Bluefruit.Periph.setConnectCallback(onConnect);
  Bluefruit.Periph.setDisconnectCallback(onDisconnect);

  bledis.setManufacturer("DIY");
  bledis.setModel("Caption Glasses v0.1");
  bledis.begin();
  bleuart.begin();
  blebas.begin();
  blebas.write(batteryPercent(readBatteryVolts()));

  startAdvertising();
  showStatus("Waiting for phone...");
}

void loop() {
  pollBle();
  uint32_t now = millis();

  if (displayOn && dirty && now - lastRedrawMs >= MIN_REDRAW_MS) {
    redraw();
  }

  if (displayOn && now - lastActivityMs >= IDLE_OFF_MS) {
    display.setPowerSave(1);  // panel off: about 10 uA
    displayOn = false;
  }

  if (now - lastBatteryMs >= BATTERY_UPDATE_MS) {
    lastBatteryMs = now;
    blebas.write(batteryPercent(readBatteryVolts()));
  }

  // delay() lets FreeRTOS idle the CPU (tickless sleep) between polls.
  delay(10);
}
