/*
 * ESP32-C3 Supermini NTP Clock
 * - 0.42" OLED SSD1306 72x40 (SW_I2C, SDA=GPIO5, SCL=GPIO6, addr=0x3C)
 * - WiFi: NVS credentials + SoftAP web config (http://192.168.4.1)
 * - NTP: UTC+8 (CST-8)
 * - BOOT button GPIO9: short press page switch, long press clear WiFi creds
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <time.h>
#include <U8g2lib.h>

// ---------------------------- Hardware config ----------------------------
static const int PIN_I2C_SDA = 5;
static const int PIN_I2C_SCL = 6;
static const uint8_t OLED_ADDR_7BIT = 0x3C;
static const int BOOT_PIN = 9;  // GPIO9, INPUT_PULLUP, active LOW
static const int LED_PIN = -1;  // not confirmed, disabled

// SW_I2C constructor: (rotation, clock, data, reset)
U8G2_SSD1306_72X40_ER_F_SW_I2C u8g2(U8G2_R0, /*clock=*/PIN_I2C_SCL, /*data=*/PIN_I2C_SDA, U8X8_PIN_NONE);

// ---------------------------- WiFi/NVS config ----------------------------
static const char *NVS_NS = "wifi";
static const char *NVS_KEY_SSID = "ssid";
static const char *NVS_KEY_PASS = "pass";
static const unsigned long WIFI_CONNECT_TIMEOUT_MS = 15000;
static const char *TZ_CST8 = "CST-8";
static const char *NTP1 = "ntp.aliyun.com";
static const char *NTP2 = "ntp.ntsc.ac.cn";
static const char *NTP3 = "pool.ntp.org";

// SoftAP config portal
static const char *AP_SSID_PREFIX = "ESP32-Clock-";
static const char *AP_PASS = "12345678";  // WPA2 for the temporary setup hotspot
static const char *AP_URL = "http://192.168.4.1";
static const unsigned long RESTART_DELAY_MS = 1500;

Preferences prefs;
WebServer server(80);

enum class WifiState {
  IDLE,
  CONNECTING,
  CONNECTED,
  AP_CONFIG,
};

static WifiState g_wifiState = WifiState::IDLE;
static unsigned long g_wifiStateSince = 0;
static bool g_ntpConfigured = false;
static bool g_timeSynced = false;
static unsigned long g_lastNtpCheckMs = 0;
static unsigned long g_lastStatusMs = 0;
static unsigned long g_lastDrawMs = 0;
static String g_apSsid = "";
static bool g_webStarted = false;
static unsigned long g_restartAtMs = 0;  // 0 = no pending restart

// ---------------------------- UI/Button state ----------------------------
static int g_page = 0;  // 0=time, 1=status/date
static const int PAGE_COUNT = 2;

struct ButtonState {
  bool stablePressed = false;
  bool lastRawPressed = false;
  unsigned long lastDebounceMs = 0;
  unsigned long pressStartMs = 0;
  bool longFired = false;
};

static ButtonState g_btn;
static const unsigned long DEBOUNCE_MS = 40;
static const unsigned long SHORT_PRESS_MAX_MS = 1500;
static const unsigned long LONG_PRESS_MS = 3000;

// ---------------------------- Helpers ----------------------------
static void logWifi(const String &msg) {
  Serial.print("[WIFI] ");
  Serial.println(msg);
}

static void logTime(const String &msg) {
  Serial.print("[TIME] ");
  Serial.println(msg);
}

static void logBtn(const String &msg) {
  Serial.print("[BTN] ");
  Serial.println(msg);
}

static bool loadWifiCreds(String &ssid, String &pass) {
  prefs.begin(NVS_NS, true);
  ssid = prefs.getString(NVS_KEY_SSID, "");
  pass = prefs.getString(NVS_KEY_PASS, "");
  prefs.end();
  ssid.trim();
  return ssid.length() > 0;
}

static void saveWifiCreds(const String &ssid, const String &pass) {
  prefs.begin(NVS_NS, false);
  prefs.putString(NVS_KEY_SSID, ssid);
  prefs.putString(NVS_KEY_PASS, pass);
  prefs.end();
  logWifi("creds saved");
}

static void clearWifiCreds() {
  prefs.begin(NVS_NS, false);
  prefs.clear();
  prefs.end();
  logWifi("creds cleared");
}

static String htmlEscape(const String &in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out += c; break;
    }
  }
  return out;
}

// ---------------------------- Forward declarations ----------------------------
static void startApConfig();
static void handleRoot();
static void handleSave();
static void handleNotFound();

// ---------------------------- WiFi state machine ----------------------------
static String buildApSsid() {
  // "ESP32-Clock-" + last 2 bytes of MAC in uppercase hex (e.g. ESP32-Clock-DCB8)
  String mac = WiFi.macAddress();  // "XX:XX:XX:XX:XX:XX"
  String suffix = "0000";
  if (mac.length() >= 5) {
    suffix = mac.substring(mac.length() - 5);  // "XX:XX"
    suffix.replace(":", "");
    suffix.toUpperCase();
  }
  return String(AP_SSID_PREFIX) + suffix;
}

static void startConnect(const String &ssid, const String &pass) {
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  g_wifiState = WifiState::CONNECTING;
  g_wifiStateSince = millis();
  g_ntpConfigured = false;
  logWifi("connecting ssid=" + ssid);
}

static void onWifiConnected() {
  g_wifiState = WifiState::CONNECTED;
  g_wifiStateSince = millis();
  logWifi("connected ip=" + WiFi.localIP().toString());
  if (!g_ntpConfigured) {
    configTzTime(TZ_CST8, NTP1, NTP2, NTP3);
    g_ntpConfigured = true;
    logTime("ntp configured");
  }
}

static void startApConfig() {
  g_wifiState = WifiState::AP_CONFIG;
  g_wifiStateSince = millis();
  g_ntpConfigured = false;
  g_timeSynced = false;

  // Drop any stale STA config so the driver does not reconnect an old network.
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_AP_STA);  // STA interface is needed for scanning
  g_apSsid = buildApSsid();
  bool ok = WiFi.softAP(g_apSsid.c_str(), AP_PASS);
  logWifi("softap start ssid=" + g_apSsid + " ip=" + WiFi.softAPIP().toString() + " ok=" + String(ok));

  if (!g_webStarted) {
    server.on("/", HTTP_GET, handleRoot);
    server.on("/save", HTTP_POST, handleSave);
    server.onNotFound(handleNotFound);
    server.begin();
    g_webStarted = true;
    logWifi("web server start http://192.168.4.1");
  }
}

static void handleWifi() {
  if (g_wifiState == WifiState::AP_CONFIG) {
    server.handleClient();
    return;
  }

  if (g_wifiState == WifiState::CONNECTING) {
    if (WiFi.status() == WL_CONNECTED) {
      onWifiConnected();
      return;
    }
    if (millis() - g_wifiStateSince >= WIFI_CONNECT_TIMEOUT_MS) {
      logWifi("connect timeout");
      startApConfig();
    }
    return;
  }

  if (g_wifiState == WifiState::CONNECTED) {
    if (WiFi.status() != WL_CONNECTED) {
      // Lost connection: retry with stored creds, timeout falls back to SoftAP.
      logWifi("disconnected, retrying");
      String ssid, pass;
      if (loadWifiCreds(ssid, pass)) {
        startConnect(ssid, pass);
      } else {
        logWifi("no creds");
        startApConfig();
      }
    }
    return;
  }
}

static void handleRestart() {
  if (g_restartAtMs == 0) {
    return;
  }
  if ((long)(millis() - g_restartAtMs) < 0) {
    return;
  }
  logWifi("reboot to connect");
  Serial.flush();
  delay(100);
  ESP.restart();
}

// ---------------------------- Web config handlers ----------------------------
static const char INDEX_HTML_HEAD[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32 Clock WiFi</title>
<style>body{font-family:sans-serif;margin:16px;max-width:420px}input,select{width:100%;padding:8px;margin:6px 0;box-sizing:border-box}button{padding:10px 16px;width:100%}small{color:#666}</style>
</head><body>
<h2>ESP32 Clock 配网</h2>
<p>仅支持 <b>2.4GHz</b> WiFi。设备地址：<b>http://192.168.4.1</b></p>
<form action="/save" method="post">
<p>选择扫描到的网络：
<select name="ssid_sel"><option value="">-- 请选择 --</option>
)rawliteral";

static const char INDEX_HTML_TAIL[] PROGMEM = R"rawliteral(</select></p>
<p>或手动输入 SSID（优先）：<input name="ssid" maxlength="32" placeholder="WiFi 名称"></p>
<p>密码：<input name="pass" type="password" maxlength="64" placeholder="开放网络留空"></p>
<p><button type="submit">保存并连接</button></p>
</form>
<p><small>保存后设备将重启并连接；失败会自动重新开启热点。</small></p>
</body></html>
)rawliteral";

static const char SAVE_OK_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Saved</title></head><body>
<h2>已保存</h2>
<p>设备将在约 2 秒后重启并连接目标 WiFi。</p>
<p>若连接失败（密码错误或非 2.4GHz 网络），设备会自动重新开启热点 <b>ESP32-Clock-XXXX</b>。</p>
<p>可以关闭此页面了。</p>
</body></html>
)rawliteral";

static void sendMessagePage(int code, const char *title, const String &msg) {
  String page = "<!DOCTYPE html><html><head><meta charset=\"utf-8\">";
  page += "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">";
  page += "<title>";
  page += title;
  page += "</title></head><body><h2>";
  page += title;
  page += "</h2><p>";
  page += htmlEscape(msg);
  page += "</p><p><a href=\"/\">返回配网页</a></p></body></html>";
  server.send(code, "text/html", page);
}

static void handleRoot() {
  int n = WiFi.scanNetworks();
  if (n < 0) {
    n = 0;
  }
  logWifi("scan n=" + String(n));

  String page;
  page.reserve(2000);
  page += INDEX_HTML_HEAD;
  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid.length() == 0) {
      continue;  // hidden network
    }
    String esc = htmlEscape(ssid);
    page += "<option value=\"";
    page += esc;
    page += "\">";
    page += esc;
    page += " (";
    page += String(WiFi.RSSI(i));
    page += "dBm)</option>";
  }
  page += INDEX_HTML_TAIL;
  WiFi.scanDelete();
  server.send(200, "text/html", page);
}

static void handleSave() {
  String ssid = server.arg("ssid");
  ssid.trim();
  if (ssid.length() == 0) {
    ssid = server.arg("ssid_sel");
    ssid.trim();
  }
  String pass = server.arg("pass");

  if (ssid.length() < 1 || ssid.length() > 32) {
    sendMessagePage(400, "参数错误", "SSID 长度必须为 1..32。");
    return;
  }
  if (pass.length() > 0 && pass.length() < 8) {
    sendMessagePage(400, "参数错误", "密码必须为空（开放网络）或至少 8 位。");
    return;
  }

  saveWifiCreds(ssid, pass);
  logWifi("save ssid=" + ssid + " passlen=" + String(pass.length()));

  server.send(200, "text/html", SAVE_OK_HTML);
  g_restartAtMs = millis() + RESTART_DELAY_MS;
  if (g_restartAtMs == 0) {
    g_restartAtMs = 1;  // keep 0 as "no pending restart"
  }
}

static void handleNotFound() {
  server.send(404, "text/plain", "404 not found - open http://192.168.4.1");
}

// ---------------------------- Time ----------------------------
static void handleTime() {
  if (g_wifiState != WifiState::CONNECTED) {
    return;
  }
  if (g_timeSynced) {
    // already synced; no need to spam checks
    return;
  }
  unsigned long now = millis();
  if (now - g_lastNtpCheckMs < 1000) {
    return;
  }
  g_lastNtpCheckMs = now;
  struct tm timeinfo;
  if (getLocalTime(&timeinfo, 500)) {
    // sanity check: year >= 2024
    if (timeinfo.tm_year + 1900 >= 2024) {
      g_timeSynced = true;
      logTime("synced");
    }
  } else {
    // not synced yet; keep waiting (log occasionally)
    static unsigned long lastLog = 0;
    if (now - lastLog >= 10000) {
      lastLog = now;
      logTime("sync waiting");
    }
  }
}

// ---------------------------- Button handling ----------------------------
static void handleButton() {
  bool rawPressed = (digitalRead(BOOT_PIN) == LOW);  // INPUT_PULLUP, pressed=LOW
  unsigned long now = millis();

  if (rawPressed != g_btn.lastRawPressed) {
    g_btn.lastDebounceMs = now;
    g_btn.lastRawPressed = rawPressed;
  }

  if ((now - g_btn.lastDebounceMs) < DEBOUNCE_MS) {
    return;
  }

  if (rawPressed != g_btn.stablePressed) {
    // stable state changed
    g_btn.stablePressed = rawPressed;
    if (g_btn.stablePressed) {
      // press started
      g_btn.pressStartMs = now;
      g_btn.longFired = false;
    } else {
      // released
      unsigned long held = now - g_btn.pressStartMs;
      if (!g_btn.longFired && held < SHORT_PRESS_MAX_MS) {
        g_page = (g_page + 1) % PAGE_COUNT;
        logBtn("short press page=" + String(g_page));
      }
      // if longFired, action already taken
    }
  }

  // long press detection while held
  if (g_btn.stablePressed && !g_btn.longFired) {
    unsigned long held = now - g_btn.pressStartMs;
    if (held >= LONG_PRESS_MS) {
      g_btn.longFired = true;
      logBtn("long press clear wifi");
      clearWifiCreds();
      Serial.flush();
      delay(100);
      ESP.restart();
    }
  }
}

// ---------------------------- Display ----------------------------
static void drawCentered(const char *text, const uint8_t *font, int y) {
  u8g2.setFont(font);
  int w = u8g2.getStrWidth(text);
  int x = (72 - w) / 2;
  if (x < 0) x = 0;
  u8g2.drawStr(x, y, text);
}

// Truncate text so it never exceeds maxW pixels with the given font.
static String fitText(const String &s, int maxW, const uint8_t *font) {
  u8g2.setFont(font);
  String t = s;
  while (t.length() > 0 && u8g2.getStrWidth(t.c_str()) > maxW) {
    t.remove(t.length() - 1);
  }
  return t;
}

static void drawTimePage(const struct tm &ti) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%02d:%02d", ti.tm_hour, ti.tm_min);
  // Big-ish digits for 72x40: logisoso16_tn fits well
  drawCentered(buf, u8g2_font_logisoso16_tn, 28);
}

static void drawApPage() {
  // 72x40: three short 5x7 lines, truncated to the panel width.
  String l1 = fitText("AP:" + g_apSsid, 72, u8g2_font_5x7_tf);
  String l2 = fitText("192.168.4.1", 72, u8g2_font_5x7_tf);
  String l3 = (strlen(AP_PASS) == 0) ? String("no pass") : String("PW:") + AP_PASS;
  l3 = fitText(l3, 72, u8g2_font_5x7_tf);
  u8g2.setFont(u8g2_font_5x7_tf);
  u8g2.drawStr(0, 8, l1.c_str());
  u8g2.drawStr(0, 21, l2.c_str());
  u8g2.drawStr(0, 34, l3.c_str());
}

static void drawStatusPage(const struct tm &ti, bool timeValid) {
  u8g2.setFont(u8g2_font_5x7_tf);
  char line1[16];
  char line2[16];
  char line3[16];

  if (timeValid) {
    snprintf(line1, sizeof(line1), "%02d-%02d", ti.tm_mon + 1, ti.tm_mday);
    snprintf(line2, sizeof(line2), "SEC %02d", ti.tm_sec);
  } else {
    snprintf(line1, sizeof(line1), "DATE --");
    snprintf(line2, sizeof(line2), "SEC --");
  }

  if (g_wifiState == WifiState::AP_CONFIG) {
    snprintf(line3, sizeof(line3), "SoftAP");
  } else if (g_wifiState == WifiState::CONNECTING) {
    snprintf(line3, sizeof(line3), "WiFi...");
  } else if (g_wifiState == WifiState::CONNECTED) {
    snprintf(line3, sizeof(line3), g_timeSynced ? "Synced" : "Sync...");
  } else {
    snprintf(line3, sizeof(line3), "No WiFi");
  }

  // 72x40: three small lines
  u8g2.drawStr(0, 10, line1);
  u8g2.drawStr(0, 22, line2);
  u8g2.drawStr(0, 34, line3);
}

static void drawOverlayMessage(const char *l1, const char *l2) {
  u8g2.setFont(u8g2_font_6x10_tf);
  drawCentered(l1, u8g2_font_6x10_tf, 16);
  drawCentered(l2, u8g2_font_6x10_tf, 32);
}

static void renderDisplay() {
  struct tm timeinfo;
  bool timeValid = false;
  if (g_timeSynced) {
    if (getLocalTime(&timeinfo, 10)) {
      timeValid = (timeinfo.tm_year + 1900 >= 2024);
    }
  } else {
    // Even if not marked synced, try once to display if RTC has time
    if (getLocalTime(&timeinfo, 0)) {
      if (timeinfo.tm_year + 1900 >= 2024) {
        timeValid = true;
      }
    }
  }

  u8g2.clearBuffer();

  // Overlay states take precedence for clarity
  if (g_wifiState == WifiState::AP_CONFIG) {
    drawApPage();
  } else if (!timeValid) {
    // Not synced / no time yet
    if (g_wifiState == WifiState::CONNECTING) {
      drawOverlayMessage("WiFi...", "Sync...");
    } else if (g_wifiState == WifiState::CONNECTED) {
      drawOverlayMessage("Sync...", "waiting");
    } else {
      drawOverlayMessage("No WiFi", "Sync...");
    }
  } else {
    // Time available: show pages
    if (g_page == 0) {
      drawTimePage(timeinfo);
    } else {
      drawStatusPage(timeinfo, timeValid);
    }
  }

  u8g2.sendBuffer();
}

// ---------------------------- Status log ----------------------------
static const char *wifiStateName(WifiState s) {
  switch (s) {
    case WifiState::IDLE: return "IDLE";
    case WifiState::CONNECTING: return "CONNECTING";
    case WifiState::CONNECTED: return "CONNECTED";
    case WifiState::AP_CONFIG: return "AP_CONFIG";
  }
  return "?";
}

static void printStatus() {
  if (g_wifiState == WifiState::AP_CONFIG) {
    Serial.print("[STATUS] wifi=AP_CONFIG ap_ssid=");
    Serial.print(g_apSsid);
    Serial.print(" ap_ip=192.168.4.1 page=");
    Serial.print(g_page);
    Serial.print(" heap=");
    Serial.println(ESP.getFreeHeap());
    return;
  }
  Serial.print("[STATUS] wifi=");
  Serial.print(wifiStateName(g_wifiState));
  Serial.print(" ip=");
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(WiFi.localIP().toString());
  } else {
    Serial.print("-");
  }
  Serial.print(" time_synced=");
  Serial.print(g_timeSynced ? "yes" : "no");
  Serial.print(" page=");
  Serial.print(g_page);
  Serial.print(" heap=");
  Serial.println(ESP.getFreeHeap());
}

// ---------------------------- Arduino setup/loop ----------------------------
void setup() {
  Serial.begin(115200);
  // USB CDC on boot is configured by build flags; give it a moment to enumerate
  delay(800);

  Serial.println();
  Serial.println("[BOOT] NTP clock");
  Serial.print("[BOOT] chip=");
  Serial.print(ESP.getChipModel());
  Serial.print(" mac=");
  Serial.println(WiFi.macAddress());

  pinMode(BOOT_PIN, INPUT_PULLUP);
  if (LED_PIN >= 0) {
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, LOW);
  }

  // Button initial stable state (do not mis-trigger long press on boot)
  g_btn.lastRawPressed = (digitalRead(BOOT_PIN) == LOW);
  g_btn.stablePressed = g_btn.lastRawPressed;
  g_btn.lastDebounceMs = millis();
  g_btn.pressStartMs = millis();
  // A press already held during boot (GPIO9 strapping) must not reconfigure WiFi;
  // only a fresh press during runtime can trigger the long-press action.
  g_btn.longFired = g_btn.lastRawPressed;

  // OLED init (SW_I2C as required)
  u8g2.setI2CAddress(0x3C << 1);  // 8-bit address
  u8g2.begin();
  u8g2.setPowerSave(0);
  u8g2.clearBuffer();
  drawOverlayMessage("Booting", "NTP clk");
  u8g2.sendBuffer();

  WiFi.persistent(false);

  // WiFi credentials: STA when present, SoftAP config portal otherwise
  String ssid, pass;
  bool hasCreds = loadWifiCreds(ssid, pass);
  if (hasCreds) {
    logWifi("creds found ssid=" + ssid);
    startConnect(ssid, pass);
  } else {
    logWifi("no creds");
    startApConfig();
  }

  g_lastStatusMs = millis();
  g_lastDrawMs = 0;
}

void loop() {
  unsigned long now = millis();

  handleButton();
  handleWifi();
  handleTime();
  handleRestart();

  if (now - g_lastDrawMs >= 250) {
    g_lastDrawMs = now;
    renderDisplay();
  }

  if (now - g_lastStatusMs >= 10000) {
    g_lastStatusMs = now;
    printStatus();
  }

  delay(5);  // small yield; keeps loop responsive without busy spin
}
