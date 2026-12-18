/*
 * ESP32-C3 Supermini onboard LED probe
 * - 0.42" OLED SSD1306 72x40 (SW_I2C, SDA=GPIO5, SCL=GPIO6, addr=0x3C)
 * - Drives each candidate GPIO HIGH/LOW for 2 rounds, then PWM brightness test
 * - Prints every step on serial as [LEDPROBE] ... so /tmp/led_probe.log shows
 *   which GPIO / level / PWM value was active when the blue LED lit up.
 * - User watches the blue LED and reports the GPIO + polarity + PWM behaviour.
 *
 * Candidate GPIOs exclude: OLED 5/6, USB 18/19, UART0 20/21, SPI flash 11-17,
 * BOOT 9.
 */

#include <Arduino.h>
#include <U8g2lib.h>

// ---------------------------- Hardware config ----------------------------
static const int PIN_I2C_SDA = 5;
static const int PIN_I2C_SCL = 6;
static const uint8_t OLED_ADDR_7BIT = 0x3C;

// SW_I2C constructor: (rotation, clock, data, reset)
U8G2_SSD1306_72X40_ER_F_SW_I2C u8g2(U8G2_R0, /*clock=*/PIN_I2C_SCL, /*data=*/PIN_I2C_SDA, U8X8_PIN_NONE);

// ---------------------------- Probe config ----------------------------
static const uint8_t CANDIDATE_GPIOS[] = {0, 1, 2, 3, 4, 7, 8, 10};
static const int CANDIDATE_COUNT = sizeof(CANDIDATE_GPIOS) / sizeof(CANDIDATE_GPIOS[0]);

static const int ROUNDS = 2;
static const unsigned long LEVEL_MS = 1800;   // HIGH or LOW dwell per step (slow for visual ID)
static const unsigned long GAP_MS = 500;      // gap between GPIOs
static const unsigned long PWM_STEP_MS = 600; // dwell per PWM value

// 0 -> 255 -> 0 ramp so both directions and the extremes are visible.
static const uint8_t PWM_STEPS[] = {0, 64, 128, 192, 255, 128, 0};
static const int PWM_STEP_COUNT = sizeof(PWM_STEPS) / sizeof(PWM_STEPS[0]);

// Reboot detection across resets: RTC memory survives a software reset.
// Only skip a pin after back-to-back reboots on the same pin (a single reset
// can just be a re-flash or a manual reset in the middle of a run).
RTC_NOINIT_ATTR static uint32_t g_rtcMagic;
RTC_NOINIT_ATTR static int32_t g_rtcLastPin;    // pin being tested at reset
RTC_NOINIT_ATTR static int32_t g_rtcRebootPin;  // pin of the previous reboot
RTC_NOINIT_ATTR static uint32_t g_rtcReboots;   // consecutive reboots on that pin
static const uint32_t RTC_MAGIC = 0x4C454450;  // "LEDP"
static const uint32_t REBOOT_SKIP_THRESHOLD = 2;

static bool g_skipPin[64];

// ---------------------------- OLED helpers ----------------------------
// Draw up to 4 lines with the 5x7 font inside the 72x40 panel.
static void showLines(const char *l1, const char *l2 = nullptr, const char *l3 = nullptr, const char *l4 = nullptr) {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_5x7_tf);
  const char *lines[4] = {l1, l2, l3, l4};
  for (int i = 0; i < 4; i++) {
    if (lines[i] != nullptr) {
      u8g2.drawStr(0, 8 + i * 9, lines[i]);
    }
  }
  u8g2.sendBuffer();
}

// ---------------------------- Probe steps ----------------------------
// Drive one level on one GPIO, show it on the OLED and log it on serial.
static void driveLevel(int gpio, bool high) {
  char pinLine[16];
  snprintf(pinLine, sizeof(pinLine), "GPIO %d", gpio);

  pinMode(gpio, OUTPUT);
  digitalWrite(gpio, high ? HIGH : LOW);

  showLines("LED PROBE", pinLine, high ? "LEVEL H" : "LEVEL L", "watch BLUE");
  Serial.printf("[LEDPROBE] gpio=%d level=%c ms=%lu\n", gpio, high ? 'H' : 'L', millis());

  delay(LEVEL_MS);
}

// Arduino-ESP32 2.x analogWrite() permanently claims one LEDC channel per pin
// (6 channels on the C3) and never frees it. With 8 candidates the table runs
// out, so the remaining pins share one extra channel.
static const uint8_t PWM_SHARED_CHANNEL = 5;
static bool g_sharedPwmReady = false;

static void pwmWrite(int gpio, uint8_t value) {
  analogWrite(gpio, value);
  if (analogGetChannel((uint8_t)gpio) < 0) {  // no channel left for this pin
    if (!g_sharedPwmReady) {
      ledcSetup(PWM_SHARED_CHANNEL, 1000, 8);
      g_sharedPwmReady = true;
    }
    ledcAttachPin(gpio, PWM_SHARED_CHANNEL);
    ledcWrite(PWM_SHARED_CHANNEL, value);
  }
}

// Ramp PWM 0 -> 255 -> 0 on one GPIO to check brightness control.
static void pwmTest(int gpio) {
  char pinLine[16];
  snprintf(pinLine, sizeof(pinLine), "GPIO %d", gpio);

  pinMode(gpio, OUTPUT);
  for (int i = 0; i < PWM_STEP_COUNT; i++) {
    uint8_t v = PWM_STEPS[i];
    pwmWrite(gpio, v);

    char pwmLine[16];
    snprintf(pwmLine, sizeof(pwmLine), "PWM %u", v);
    showLines(pinLine, pwmLine);

    Serial.printf("[LEDPROBE] gpio=%d pwm=%u\n", gpio, v);
    delay(PWM_STEP_MS);
  }
  if (analogGetChannel((uint8_t)gpio) >= 0) {
    analogWrite(gpio, 0);
  } else {
    ledcWrite(PWM_SHARED_CHANNEL, 0);
  }
  ledcDetachPin(gpio);
  pinMode(gpio, INPUT);  // back to high-Z
}

// ---------------------------- Arduino entry points ----------------------------
void setup() {
  Serial.begin(115200);
  delay(800);  // give the USB CDC host time to attach

  u8g2.setI2CAddress(OLED_ADDR_7BIT << 1);
  u8g2.begin();

  // Reboot detection: count consecutive reboots on the same pin and only
  // skip it once the board keeps dying there.
  if (g_rtcMagic == RTC_MAGIC && g_rtcLastPin >= 0) {
    if (g_rtcRebootPin == g_rtcLastPin) {
      g_rtcReboots++;
    } else {
      g_rtcRebootPin = g_rtcLastPin;
      g_rtcReboots = 1;
    }
    Serial.printf("[LEDPROBE] reboot after gpio=%ld (count=%lu)\n",
                  (long)g_rtcLastPin, (unsigned long)g_rtcReboots);
    if (g_rtcReboots >= REBOOT_SKIP_THRESHOLD &&
        g_rtcLastPin < (int32_t)(sizeof(g_skipPin) / sizeof(g_skipPin[0]))) {
      g_skipPin[g_rtcLastPin] = true;
      Serial.printf("[LEDPROBE] repeated reboots, skipping gpio=%ld\n", (long)g_rtcLastPin);
    }
  } else {
    g_rtcReboots = 0;
    g_rtcRebootPin = -1;
  }
  g_rtcMagic = RTC_MAGIC;

  Serial.println("[LEDPROBE] start");
  // Countdown so a human has time to start watching the blue LED.
  for (int s = 15; s > 0; s--) {
    char ready[16];
    snprintf(ready, sizeof(ready), "READY %d", s);
    showLines("LED PROBE", ready);
    Serial.printf("[LEDPROBE] ready %d\n", s);
    delay(1000);
  }
  showLines("LED PROBE", "start");
  delay(500);

  for (int round = 1; round <= ROUNDS; round++) {
    for (int i = 0; i < CANDIDATE_COUNT; i++) {
      int gpio = CANDIDATE_GPIOS[i];
      if (g_skipPin[gpio]) {
        continue;
      }
      g_rtcLastPin = gpio;
      driveLevel(gpio, true);
      driveLevel(gpio, false);
      pinMode(gpio, INPUT);  // back to high-Z after the pair
      delay(GAP_MS);
    }
  }

  // PWM brightness test on every candidate.
  for (int i = 0; i < CANDIDATE_COUNT; i++) {
    int gpio = CANDIDATE_GPIOS[i];
    if (g_skipPin[gpio]) {
      continue;
    }
    g_rtcLastPin = gpio;
    pwmTest(gpio);
    delay(GAP_MS);
  }

  g_rtcMagic = 0;  // clean finish: next boot is a normal one
  showLines("Done", "Tell me");
  Serial.println("[LEDPROBE] done");
}

void loop() {
  static unsigned long lastHeartbeatMs = 0;
  if (millis() - lastHeartbeatMs >= 1000) {
    lastHeartbeatMs = millis();
    Serial.println("[LEDPROBE] done waiting");
  }
}
