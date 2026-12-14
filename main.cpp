#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

// XIAO ESP32S3 -> Waveshare 2inch LCD Module (SKU 17344)
namespace Pins {
constexpr int kCs = 3;        // XIAO D2  -> LCD CS
constexpr int kDc = 4;        // XIAO D3  -> LCD DC
constexpr int kReset = 5;     // XIAO D4  -> LCD RST
constexpr int kBacklight = 6; // XIAO D5  -> LCD BL
constexpr int kClock = 7;     // XIAO D8  -> LCD CLK
constexpr int kMosi = 9;      // XIAO D10 -> LCD DIN
constexpr int kModeButton = 1;       // XIAO D0 -> switch -> GND
constexpr int kBrightnessButton = 2; // XIAO D1 -> switch -> GND
}  // namespace Pins

Adafruit_ST7789 display(&SPI, Pins::kCs, Pins::kDc, Pins::kReset);

constexpr int16_t kScreenWidth = 320;
constexpr int16_t kScreenHeight = 240;
constexpr int16_t kPortraitWidth = 240;
constexpr int16_t kPortraitHeight = 320;
GFXcanvas16* tickerCanvas = nullptr;
constexpr char kTickerText[] = "PK shampoo";

// Extra-large five-by-seven dot characters. Only a few letters are visible at
// once; the complete name is read as it travels across the whole LCD.
constexpr int16_t kDotPitch = 28;
constexpr int16_t kDotRadius = 13;
constexpr int16_t kGlyphColumns = 5;
constexpr int16_t kGlyphRows = 7;
constexpr int16_t kGlyphAdvance = 6 * kDotPitch;
constexpr int16_t kTickerTextWidth =
    (sizeof(kTickerText) - 1) * kGlyphAdvance - kDotPitch;

constexpr int16_t kTextClipLeft = 0;
constexpr int16_t kTextClipRight = kScreenWidth - 1;
constexpr int16_t kTextY = 23;
// Repeat the phrase after a short half-character space. Drawing two copies at
// once removes the long all-black interval at the end of each pass.
constexpr int16_t kTickerSpacing = kGlyphAdvance / 2;
constexpr int16_t kTickerCycleWidth = kTickerTextWidth + kTickerSpacing;

constexpr int16_t kPortraitDotPitch = 14;
constexpr int16_t kPortraitDotRadius = 6;
constexpr int16_t kPortraitGlyphAdvance = 108;
constexpr int16_t kPortraitTextCycleHeight =
    (sizeof(kTickerText) - 1) * kPortraitGlyphAdvance +
    kPortraitGlyphAdvance / 2;

constexpr uint16_t kScrollPixelsPerSecond = 100;
constexpr uint16_t kFrameIntervalMs = 33;  // About 30 fps.
constexpr uint16_t kButtonDebounceMs = 35;
constexpr uint8_t kBacklightPwmChannel = 0;
constexpr uint16_t kBacklightPwmFrequency = 5000;
constexpr uint8_t kBacklightLevels[] = {64, 140, 255};

enum class DisplayMode : uint8_t {
  kLandscape,
  kPortrait,
};

DisplayMode displayMode = DisplayMode::kLandscape;
uint8_t brightnessIndex = 2;

struct DebouncedButton {
  explicit DebouncedButton(int buttonPin) : pin(buttonPin) {}

  int pin;
  bool lastRawHigh = true;
  bool stableHigh = true;
  uint32_t changedAtMs = 0;
};

DebouncedButton modeButton{Pins::kModeButton};
DebouncedButton brightnessButton{Pins::kBrightnessButton};

struct DotGlyph {
  char character;
  uint8_t rows[kGlyphRows];
};

// Five-bit rows, most-significant bit on the left. Lowercase characters are
// squared off to match the orange LED lettering in the reference image.
constexpr DotGlyph kDotGlyphs[] = {
    {'P', {0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000,
           0b10000}},
    {'K', {0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010,
           0b10001}},
    {'s', {0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001,
           0b11110}},
    {'h', {0b10000, 0b10000, 0b10110, 0b11001, 0b10001, 0b10001,
           0b10001}},
    {'a', {0b00000, 0b01110, 0b00001, 0b01111, 0b10001, 0b10011,
           0b01101}},
    {'m', {0b00000, 0b11010, 0b10101, 0b10101, 0b10101, 0b10101,
           0b10101}},
    {'p', {0b00000, 0b11110, 0b10001, 0b11110, 0b10000, 0b10000,
           0b10000}},
    {'o', {0b00000, 0b01110, 0b10001, 0b10001, 0b10001, 0b10001,
           0b01110}},
};

const uint8_t* findDotGlyph(char character) {
  for (const DotGlyph& glyph : kDotGlyphs) {
    if (glyph.character == character) return glyph.rows;
  }
  return nullptr;
}

void drawOrangeDot(Adafruit_GFX& target, int16_t x, int16_t y,
                   int16_t radius = kDotRadius) {
  // Concentric, centered colors keep every dot bright and remove the previous
  // diagonal shadow/highlight effect.
  target.fillCircle(x, y, radius, display.color565(255, 72, 0));
  target.fillCircle(x, y, max<int16_t>(2, radius - 5),
                    display.color565(255, 190, 0));
  target.fillCircle(x, y, max<int16_t>(1, radius / 4),
                    display.color565(255, 255, 190));
}

void drawDotText(Adafruit_GFX& target, int16_t originX, int16_t originY) {
  for (size_t characterIndex = 0;
       characterIndex < sizeof(kTickerText) - 1; ++characterIndex) {
    const int16_t glyphX = originX + characterIndex * kGlyphAdvance;
    if (glyphX > kTextClipRight ||
        glyphX + kGlyphColumns * kDotPitch < kTextClipLeft) {
      continue;
    }

    const uint8_t* rows = findDotGlyph(kTickerText[characterIndex]);
    if (rows == nullptr) continue;  // Space.

    for (int16_t row = 0; row < kGlyphRows; ++row) {
      for (int16_t column = 0; column < kGlyphColumns; ++column) {
        if ((rows[row] & (1U << (kGlyphColumns - 1 - column))) == 0) {
          continue;
        }
        const int16_t x = glyphX + column * kDotPitch + kDotRadius;
        const int16_t y = originY + row * kDotPitch + kDotRadius;
        if (x < kTextClipLeft || x > kTextClipRight) continue;
        drawOrangeDot(target, x, y);
      }
    }
  }
}

void drawPortraitText(Adafruit_GFX& target, int16_t originY) {
  const int16_t glyphWidth = kGlyphColumns * kPortraitDotPitch;
  const int16_t originX = (target.width() - glyphWidth) / 2;

  for (size_t characterIndex = 0;
       characterIndex < sizeof(kTickerText) - 1; ++characterIndex) {
    const int16_t glyphY = originY + characterIndex * kPortraitGlyphAdvance;
    if (glyphY > target.height() ||
        glyphY + kGlyphRows * kPortraitDotPitch < 0) {
      continue;
    }

    const uint8_t* rows = findDotGlyph(kTickerText[characterIndex]);
    if (rows == nullptr) continue;

    for (int16_t row = 0; row < kGlyphRows; ++row) {
      for (int16_t column = 0; column < kGlyphColumns; ++column) {
        if ((rows[row] & (1U << (kGlyphColumns - 1 - column))) == 0) {
          continue;
        }
        const int16_t x =
            originX + column * kPortraitDotPitch + kPortraitDotRadius;
        const int16_t y =
            glyphY + row * kPortraitDotPitch + kPortraitDotRadius;
        drawOrangeDot(target, x, y, kPortraitDotRadius);
      }
    }
  }
}

void drawNeonRails(Adafruit_GFX& target) {
  const int16_t width = target.width();
  const int16_t height = target.height();

  if (height > width) {
    // Keep the rails in their rotated physical positions in portrait mode:
    // rotation 2 swaps logical left/right, so draw cyan on logical left to
    // keep physical magenta on the left and cyan on the right.
    target.fillRect(0, 0, 10, height, display.color565(0, 18, 30));
    target.fillRect(2, 0, 6, height, display.color565(0, 95, 130));
    target.fillRect(4, 0, 3, height, display.color565(0, 235, 255));
    target.drawFastVLine(5, 0, height, display.color565(210, 255, 255));

    target.fillRect(width - 10, 0, 10, height,
                    display.color565(30, 0, 22));
    target.fillRect(width - 8, 0, 6, height,
                    display.color565(135, 0, 95));
    target.fillRect(width - 7, 0, 3, height,
                    display.color565(255, 0, 190));
    target.drawFastVLine(width - 6, 0, height,
                         display.color565(255, 210, 245));
    return;
  }

  // Cyan glow along the top edge.
  target.fillRect(0, 0, width, 10, display.color565(0, 18, 30));
  target.fillRect(0, 2, width, 6, display.color565(0, 95, 130));
  target.fillRect(0, 4, width, 3, display.color565(0, 235, 255));
  target.drawFastHLine(0, 5, width,
                       display.color565(210, 255, 255));

  // Magenta glow along the bottom edge.
  target.fillRect(0, height - 10, width, 10,
                  display.color565(30, 0, 22));
  target.fillRect(0, height - 8, width, 6,
                  display.color565(135, 0, 95));
  target.fillRect(0, height - 7, width, 3,
                  display.color565(255, 0, 190));
  target.drawFastHLine(0, height - 6, width,
                       display.color565(255, 210, 245));
}

bool configureDisplayMode(DisplayMode newMode) {
  delete tickerCanvas;
  tickerCanvas = nullptr;

  const bool portrait = newMode == DisplayMode::kPortrait;
  tickerCanvas = new GFXcanvas16(portrait ? kPortraitWidth : kScreenWidth,
                                 portrait ? kPortraitHeight : kScreenHeight);
  if (tickerCanvas == nullptr || tickerCanvas->getBuffer() == nullptr) {
    Serial.println("error: unable to allocate ticker frame buffer");
    return false;
  }

  displayMode = newMode;
  display.setRotation(portrait ? 2 : 3);
  display.fillScreen(ST77XX_BLACK);
  return true;
}

void applyBacklight() {
  ledcWrite(kBacklightPwmChannel, kBacklightLevels[brightnessIndex]);
}

bool wasPressed(DebouncedButton& button, uint32_t nowMs) {
  const bool rawHigh = digitalRead(button.pin) == HIGH;
  if (rawHigh != button.lastRawHigh) {
    button.lastRawHigh = rawHigh;
    button.changedAtMs = nowMs;
  }
  if (nowMs - button.changedAtMs < kButtonDebounceMs ||
      rawHigh == button.stableHigh) {
    return false;
  }
  button.stableHigh = rawHigh;
  return !button.stableHigh;
}

void initializeButton(DebouncedButton& button, const char* name) {
  // Do not treat a button that is held during power-up as a new press. This
  // keeps the ticker visible while the guitar wiring is being connected and
  // prevents an accidental mode change when USB power is plugged in.
  const bool rawHigh = digitalRead(button.pin) == HIGH;
  button.lastRawHigh = rawHigh;
  button.stableHigh = rawHigh;
  button.changedAtMs = millis();
  if (!rawHigh) {
    Serial.printf("warning: %s button is LOW at startup; ignored until release\n",
                  name);
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(Pins::kModeButton, INPUT_PULLUP);
  pinMode(Pins::kBrightnessButton, INPUT_PULLUP);
  initializeButton(modeButton, "mode/D0");
  initializeButton(brightnessButton, "brightness/D1");

  ledcSetup(kBacklightPwmChannel, kBacklightPwmFrequency, 8);
  ledcAttachPin(Pins::kBacklight, kBacklightPwmChannel);
  ledcWrite(kBacklightPwmChannel, 0);

  SPI.begin(Pins::kClock, -1, Pins::kMosi, Pins::kCs);
  display.init(240, 320, SPI_MODE0);
  display.setSPISpeed(80000000);
  if (!configureDisplayMode(DisplayMode::kLandscape)) {
    while (true) delay(1000);
  }
  applyBacklight();

  Serial.println(
      "PK shampoo display: D0=landscape/portrait, D1=brightness");
}

void loop() {
  static uint32_t previousMicros = micros();
  static uint32_t scrollSubpixels = 0;
  static int16_t tickerScroll = 0;
  static int16_t portraitScroll = 0;
  static uint32_t previousFrameMs = 0;
  static uint32_t fpsStartedMs = millis();
  static uint16_t frames = 0;

  const uint32_t nowMs = millis();

  if (wasPressed(modeButton, nowMs)) {
    const DisplayMode newMode = static_cast<DisplayMode>(
        (static_cast<uint8_t>(displayMode) + 1) % 2);
    if (!configureDisplayMode(newMode)) {
      while (true) delay(1000);
    }
    tickerScroll = 0;
    portraitScroll = 0;
    scrollSubpixels = 0;
    previousMicros = micros();
    Serial.printf("display mode: %u\n", static_cast<unsigned>(displayMode));
  }

  if (wasPressed(brightnessButton, nowMs)) {
    brightnessIndex = (brightnessIndex + 1) %
                      (sizeof(kBacklightLevels) / sizeof(kBacklightLevels[0]));
    applyBacklight();
    Serial.printf("brightness: %u\n", kBacklightLevels[brightnessIndex]);
  }

  if (nowMs - previousFrameMs < kFrameIntervalMs) return;
  previousFrameMs = nowMs;

  const uint32_t nowMicros = micros();
  const uint32_t elapsedMicros = nowMicros - previousMicros;
  previousMicros = nowMicros;
  scrollSubpixels += elapsedMicros * kScrollPixelsPerSecond;
  const uint16_t movedPixels = scrollSubpixels / 1000000UL;
  if (displayMode == DisplayMode::kPortrait) {
    portraitScroll =
        (portraitScroll + movedPixels) % kPortraitTextCycleHeight;
  } else {
    tickerScroll = (tickerScroll + movedPixels) % kTickerCycleWidth;
  }
  scrollSubpixels %= 1000000UL;

  // Compose the complete frame off-screen, then transfer it in one pass. This
  // prevents the black clear operation from appearing as a diagonal flicker.
  tickerCanvas->fillScreen(ST77XX_BLACK);
  drawNeonRails(*tickerCanvas);
  if (displayMode == DisplayMode::kPortrait) {
    // rotation 2 reverses the physical Y axis. Moving upward in the logical
    // buffer preserves the requested physical downward flow.
    const int16_t firstTextY = -portraitScroll;
    drawPortraitText(*tickerCanvas, firstTextY);
    drawPortraitText(*tickerCanvas,
                     firstTextY + kPortraitTextCycleHeight);
  } else {
    const int16_t firstTextX = -tickerScroll;
    drawDotText(*tickerCanvas, firstTextX, kTextY);
    drawDotText(*tickerCanvas, firstTextX + kTickerCycleWidth, kTextY);
  }
  display.drawRGBBitmap(0, 0, tickerCanvas->getBuffer(),
                        tickerCanvas->width(), tickerCanvas->height());
  ++frames;

  if (nowMs - fpsStartedMs >= 1000) {
    Serial.printf("PK shampoo fullscreen ticker: %u fps\n", frames);
    frames = 0;
    fpsStartedMs = nowMs;
  }
}
