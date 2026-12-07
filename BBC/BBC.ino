// timound - Afficheur BBC 6 Music + telecommande moOde sur e-paper 1,54" (ESP32-S3)
// Configuration privee : copiez BBC/secrets.example.h en BBC/secrets.h
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <SPI.h>
#include <vector>
#include <ArduinoJson.h>
#include <GxEPD2_BW.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include <Fonts/FreeSansBold9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <Fonts/FreeSans9pt7b.h>

#include "secrets.h"   // WIFI_SSID, WIFI_PASS, MOODE_IP
#include "scenes.h"    // SCENE_B64[], N_SCENES

// ================= CONFIG =================
#define EPD_PWR 6
#define EPD_BUSY 8
#define EPD_RST 9
#define EPD_DC 10
#define EPD_CS 11
#define EPD_SCLK 12
#define EPD_MOSI 13
#define TP_INT 21
#define TP_RST 7
#define I2C_SDA 47
#define I2C_SCL 48
#define BAT_HOLD 17
#define FT_ADDR 0x38
#define BTN_BOOT 0
#define BTN_PWR 18

#define VOL_STEP 3
#define PLAYER_MS 10000
#define HISTORY_MS 20000
#define REPEAT_DELAY_MS 600
#define REPEAT_EVERY_MS 250

#define TITLE_TOP 8
#define TITLE_H 92
#define ARTIST_TOP 110
#define ARTIST_H 40
#define SCENE_X 4
#define SCENE_Y 158
#define BAN_TOP 154
#define TEXT_X 10
#define TEXT_W 182

#define TOUCH_SWAP_XY 0
#define TOUCH_FLIP_X 0
#define TOUCH_FLIP_Y 0
#define TOUCH_MAX_X 200
#define TOUCH_MAX_Y 200

#define REBOOT_AFTER_MS (12UL * 3600UL * 1000UL)
#define MIN_BLOCK_BYTES 30000
#define FAILS_REBOOT 15

const char* BBC_URL =
 "https://rms.api.bbc.co.uk/v2/services/bbc_6music/segments/latest?experience=domestic&offset=0&limit=3";
const uint32_t POLL_MS = 45000;
// ==========================================

GxEPD2_BW<GxEPD2_154_D67, GxEPD2_154_D67::HEIGHT>
  display(GxEPD2_154_D67(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));

#define COL_K GxEPD_BLACK
#define COL_W GxEPD_WHITE

char curTitle[96] = "", curArtist[96] = "";
char statusMsg[64] = "Demarrage...", drawnStatus[64] = "";
char mbuf[1536];

struct Hist { char title[48]; char artist[40]; char ago[20]; };
Hist hist[3];
int histN = 0, histBest = 0;

bool isPlaying = true, touchOk = false;
int vol = 50, bbcFails = 0;
volatile int lastWifiReason = 0;

enum Page { PG_MAIN = 0, PG_PLAYER, PG_HIST };
int page = PG_MAIN;
uint32_t playerEnd = 0, histEnd = 0;

uint8_t sceneBag[N_SCENES];
int bagPos = N_SCENES, lastScene = -1, sceneId = 0;
uint8_t sceneBits[240];

WiFiClientSecure secureClient;
JsonDocument gdoc, gfilter;

// ---------- Texte ----------
void asciiFoldTo(const char* in, char* out, size_t n) {
  size_t o = 0, len = strlen(in);
  auto put = [&](char c) { if (o + 1 < n) out[o++] = c; };
  for (size_t i = 0; i < len; i++) {
    uint8_t c = in[i];
    if (c < 0x80) { put((char)c); continue; }
    if (c == 0xC3 && i + 1 < len) {
      uint8_t d = in[++i]; char r = '?';
      if (d >= 0x80 && d <= 0x85) r = 'A'; else if (d == 0x87) r = 'C';
      else if (d >= 0x88 && d <= 0x8B) r = 'E'; else if (d >= 0x8C && d <= 0x8F) r = 'I';
      else if (d == 0x91) r = 'N'; else if (d >= 0x92 && d <= 0x96) r = 'O';
      else if (d >= 0x99 && d <= 0x9C) r = 'U'; else if (d == 0x9D) r = 'Y';
      else if (d >= 0xA0 && d <= 0xA5) r = 'a'; else if (d == 0xA7) r = 'c';
      else if (d >= 0xA8 && d <= 0xAB) r = 'e'; else if (d >= 0xAC && d <= 0xAF) r = 'i';
      else if (d == 0xB1) r = 'n'; else if (d >= 0xB2 && d <= 0xB6) r = 'o';
      else if (d >= 0xB9 && d <= 0xBC) r = 'u'; else if (d == 0xBD || d == 0xBF) r = 'y';
      put(r); continue;
    }
    if (c == 0xE2 && i + 2 < len) {
      uint8_t d = in[i + 1], e = in[i + 2]; i += 2;
      if (d == 0x80 && (e == 0x98 || e == 0x99)) put('\'');
      else if (d == 0x80 && (e == 0x9C || e == 0x9D)) put('"');
      else if (d == 0x80 && (e == 0x93 || e == 0x94)) put('-');
      continue;
    }
    while (i + 1 < len && ((uint8_t)in[i + 1] & 0xC0) == 0x80) i++;
  }
  out[o] = 0;
}

static int lineH(const GFXfont* f) { return f ? f->yAdvance : 10; }

// Le retour a la ligne automatique est coupe : la mesure donne la vraie largeur
int textW(const String& s, const GFXfont* f) {
  display.setTextWrap(false);
  display.setFont(f); display.setTextSize(1);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  return w;
}

void wrapLines(const String& s, const GFXfont* f, int maxW, std::vector<String>& out) {
  out.clear();
  String line = "", word = "";
  int n = s.length();
  for (int i = 0; i <= n; i++) {
    char c = (i < n) ? s[i] : ' ';
    if (c != ' ') { word += c; continue; }
    if (!word.length()) continue;
    while (word.length() > 1 && textW(word, f) > maxW) {
      if (line.length()) { out.push_back(line); line = ""; }
      int cut = word.length() - 1;
      while (cut > 1 && textW(word.substring(0, cut), f) > maxW) cut--;
      out.push_back(word.substring(0, cut));
      word = word.substring(cut);
    }
    String trial = line.length() ? line + " " + word : word;
    if (!line.length() || textW(trial, f) <= maxW) line = trial;
    else { out.push_back(line); line = word; }
    word = "";
  }
  if (line.length()) out.push_back(line);
}

const GFXfont* TITLE_FONTS[5]  = { &FreeSansBold18pt7b, &FreeSansBold12pt7b, &FreeSansBold9pt7b, &FreeSans9pt7b, nullptr };
const GFXfont* ARTIST_FONTS[4] = { &FreeSansBold12pt7b, &FreeSansBold9pt7b, &FreeSans9pt7b, nullptr };

static int gAsc = 0, gDesc = 0;
void fontMetrics(const GFXfont* f) {
  display.setFont(f); display.setTextSize(1);
  int16_t x1, y1; uint16_t w, hh;
  display.getTextBounds("Ag", 0, 0, &x1, &y1, &w, &hh);
  gAsc = -y1; gDesc = (int)hh - gAsc; if (gDesc < 0) gDesc = 0;
}

void drawFitBlock(const String& text, int top, int h, const GFXfont* const* fonts, int nf) {
  if (!text.length()) return;
  std::vector<String> lines;
  int k = -1;
  for (int i = 0; i < nf; i++) {
    fontMetrics(fonts[i]);
    int asc = gAsc, desc = gDesc, lh = lineH(fonts[i]);
    wrapLines(text, fonts[i], TEXT_W, lines);
    if (asc + ((int)lines.size() - 1) * lh + desc <= h) { k = i; break; }
  }
  if (k < 0) {
    k = nf - 1;
    fontMetrics(fonts[k]);
    int maxL = (h - gAsc - gDesc) / lineH(fonts[k]) + 1;
    if (maxL < 1) maxL = 1;
    wrapLines(text, fonts[k], TEXT_W, lines);
    if ((int)lines.size() > maxL) {
      lines.resize(maxL);
      String& L = lines[maxL - 1];
      while (L.length() > 1 && textW(L + "...", fonts[k]) > TEXT_W) L.remove(L.length() - 1);
      L += "...";
    }
  }
  const GFXfont* f = fonts[k];
  for (auto& L : lines) {
    bool cut = false;
    while (L.length() > 4 && textW(L, f) > TEXT_W) { L.remove(L.length() - 1); cut = true; }
    if (cut) { L.remove(L.length() - 3); L += "..."; }
  }
  fontMetrics(f);
  int lh = lineH(f);
  int ext = gAsc + ((int)lines.size() - 1) * lh + gDesc;
  int y0 = top + (h - ext) / 2 + gAsc;
  display.setTextColor(COL_K);
  for (size_t i = 0; i < lines.size(); i++) { display.setCursor(TEXT_X, y0 + i * lh); display.print(lines[i]); }
}

String fitText(const char* s, const GFXfont* f, int maxW) {
  String t = s;
  if (textW(t, f) <= maxW) return t;
  while (t.length() > 2 && textW(t + "...", f) > maxW) t.remove(t.length() - 1);
  return t + "...";
}

void makeAgo(const char* label, bool now, char* sh, size_t ns) {
  if (now) { strlcpy(sh, "EN COURS", ns); return; }
  char low[32]; size_t i = 0;
  for (; label[i] && i < sizeof(low) - 1; i++) low[i] = tolower((unsigned char)label[i]);
  low[i] = 0;
  const char* p = label;
  while (*p && !isdigit((unsigned char)*p)) p++;
  bool hasNum = (*p != 0);
  int num = hasNum ? atoi(p) : 0;
  if (hasNum && strstr(low, "hour"))      snprintf(sh, ns, "il y a %d h", num);
  else if (hasNum && strstr(low, "min"))  snprintf(sh, ns, "il y a %d min", num);
  else if (hasNum && strstr(low, "sec"))  snprintf(sh, ns, "il y a %d s", num);
  else if (hasNum && strstr(low, "day"))  snprintf(sh, ns, "il y a %d j", num);
  else if (strstr(low, "just") || strstr(low, "now")) strlcpy(sh, "a l'instant", ns);
  else { asciiFoldTo(label, sh, ns); if (!sh[0]) strlcpy(sh, "recemment", ns); }
}

// ---------- Scenes pixel-art ----------
static int b64v(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  return c == '+' ? 62 : 63;
}

// base64 -> octets -> decompression (0x00 suivi du nombre de zeros) -> 240 octets
void decodeScene(int id) {
  const char* s = SCENE_B64[id];
  uint8_t tmp[400];
  int n = 0, bits = 0;
  uint32_t acc = 0;
  for (; *s && *s != '='; s++) {
    acc = ((acc << 6) | b64v(*s)) & 0xFFFFFF;
    bits += 6;
    if (bits >= 8) { bits -= 8; if (n < 400) tmp[n++] = (acc >> bits) & 0xFF; }
  }
  int o = 0;
  for (int i = 0; i < n && o < 240; i++) {
    if (tmp[i] == 0) {
      int k = (i + 1 < n) ? tmp[i + 1] : 0;
      i++;
      while (k-- > 0 && o < 240) sceneBits[o++] = 0;
    } else sceneBits[o++] = tmp[i];
  }
  while (o < 240) sceneBits[o++] = 0;
}

void drawSceneBitmap(int id) {
  decodeScene(id);
  for (int y = 0; y < 20; y++) {
    int x = 0;
    while (x < 96) {
      if (sceneBits[y * 12 + (x >> 3)] & (0x80 >> (x & 7))) {
        int s0 = x;
        while (x < 96 && (sceneBits[y * 12 + (x >> 3)] & (0x80 >> (x & 7)))) x++;
        display.fillRect(SCENE_X + s0 * 2, SCENE_Y + y * 2, (x - s0) * 2, 2, COL_K);
      } else x++;
    }
  }
}

int pickScene() {
  if (bagPos >= N_SCENES) {
    for (int i = 0; i < N_SCENES; i++) sceneBag[i] = i;
    for (int i = N_SCENES - 1; i > 0; i--) {
      int j = (int)(esp_random() % (i + 1));
      uint8_t t = sceneBag[i]; sceneBag[i] = sceneBag[j]; sceneBag[j] = t;
    }
    if (sceneBag[0] == lastScene) { uint8_t t = sceneBag[0]; sceneBag[0] = sceneBag[N_SCENES - 1]; sceneBag[N_SCENES - 1] = t; }
    bagPos = 0;
  }
  lastScene = sceneBag[bagPos++];
  return lastScene;
}

void newScene() { sceneId = pickScene(); Serial.printf("Scene %d/%d\n", sceneId + 1, N_SCENES); }

// ---------- Page principale ----------
void drawPauseBadge() {
  display.fillRoundRect(164, 162, 28, 28, 5, COL_W);
  display.drawRoundRect(164, 162, 28, 28, 5, COL_K);
  display.drawRoundRect(165, 163, 26, 26, 4, COL_K);
  display.fillRect(171, 168, 5, 15, COL_K);
  display.fillRect(180, 168, 5, 15, COL_K);
}

void drawMainPage() {
  display.fillScreen(COL_W);
  display.fillRect(0, 0, 200, 4, COL_K);
  String title = curTitle[0] ? String(curTitle) : String(statusMsg);
  drawFitBlock(title, TITLE_TOP, TITLE_H, TITLE_FONTS, 5);
  display.fillRect(10, 104, 50, 3, COL_K);
  String artist = curArtist[0] ? String(curArtist) : String("BBC 6 MUSIC");
  artist.toUpperCase();
  drawFitBlock(artist, ARTIST_TOP, ARTIST_H, ARTIST_FONTS, 4);
  drawSceneBitmap(sceneId);
  if (!isPlaying) drawPauseBadge();
}

void renderMain() {
  strlcpy(drawnStatus, statusMsg, sizeof(drawnStatus));
  display.setFullWindow();
  display.firstPage();
  do { drawMainPage(); } while (display.nextPage());
}

// ---------- Historique ----------
void drawHistoryPage() {
  display.fillScreen(COL_W);
  display.fillRect(0, 0, 200, 23, COL_K);
  display.setFont(&FreeSansBold9pt7b); display.setTextSize(1); display.setTextColor(COL_W);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds("DERNIERS TITRES", 0, 0, &x1, &y1, &w, &h);
  display.setCursor(100 - (int)w / 2 - x1, 17);
  display.print("DERNIERS TITRES");
  if (histN == 0) {
    display.setFont(&FreeSans9pt7b); display.setTextColor(COL_K);
    display.setCursor(30, 110); display.print("Pas d'historique");
    return;
  }
  for (int i = 0; i < histN; i++) {
    int y = 28 + i * 56;
    bool cur = (i == histBest);
    display.fillCircle(19, y + 15, 12, cur ? COL_K : COL_W);
    display.drawCircle(19, y + 15, 12, COL_K);
    display.drawCircle(19, y + 15, 11, COL_K);
    char num[4]; snprintf(num, sizeof(num), "%d", i + 1);
    display.setFont(&FreeSansBold9pt7b); display.setTextColor(cur ? COL_W : COL_K);
    display.getTextBounds(num, 0, 0, &x1, &y1, &w, &h);
    display.setCursor(19 - (int)w / 2 - x1, y + 21);
    display.print(num);
    display.setTextColor(COL_K);
    display.setFont(&FreeSansBold9pt7b);
    display.setCursor(38, y + 12); display.print(fitText(hist[i].title, &FreeSansBold9pt7b, 156));
    display.setFont(&FreeSans9pt7b);
    display.setCursor(38, y + 30); display.print(fitText(hist[i].artist, &FreeSans9pt7b, 156));
    display.setFont(); display.setTextSize(1);
    display.setCursor(38, y + 38); display.print(hist[i].ago);
    if (i < histN - 1) display.drawFastHLine(8, y + 52, 184, COL_K);
  }
}

void renderHistory() {
  display.setFullWindow();
  display.firstPage();
  do { drawHistoryPage(); } while (display.nextPage());
}

// ---------- Player ----------
enum { HIT_NONE = 0, HIT_PLAY, HIT_UP, HIT_DN };

int hitTest(int x, int y) {
  if (y <= 94) return HIT_PLAY;
  if (y >= 98 && x <= 64)  return HIT_DN;
  if (y >= 98 && x >= 136) return HIT_UP;
  return HIT_NONE;
}

void drawNoteBig(int x, int y) {
  display.fillCircle(x + 3, y + 11, 3, COL_K);
  display.fillRect(x + 5, y - 3, 2, 14, COL_K);
  display.drawLine(x + 7, y - 3, x + 13, y, COL_K);
  display.drawLine(x + 7, y - 2, x + 13, y + 1, COL_K);
}

void mascot(int cx, int cy, bool singing, float s) {
  auto S = [&](int v) { return (int)lroundf(v * s); };
  display.fillCircle(cx, cy, S(30), COL_K);
  display.fillCircle(cx, cy, S(30) - 3, COL_W);
  for (int a = 180; a <= 360; a += 4) {
    float t = a * DEG_TO_RAD;
    display.fillCircle(cx + (int)lroundf(cosf(t) * S(36)), cy - S(6) + (int)lroundf(sinf(t) * S(32)), 3, COL_K);
  }
  display.fillRoundRect(cx - S(40), cy - S(6), S(12), S(22), 4, COL_K);
  display.fillRoundRect(cx + S(28), cy - S(6), S(12), S(22), 4, COL_K);
  display.fillCircle(cx - S(20), cy + S(8), S(4), COL_K);
  display.fillCircle(cx + S(20), cy + S(8), S(4), COL_K);
  if (singing) {
    display.fillCircle(cx - S(10), cy - S(3), S(4), COL_K);
    display.fillCircle(cx + S(10), cy - S(3), S(4), COL_K);
    display.fillCircle(cx, cy + S(13), S(9), COL_K);
    display.fillRect(cx - S(10), cy + S(3), S(21), S(10), COL_W);
    display.fillCircle(cx, cy + S(18), S(3), COL_W);
    drawNoteBig(cx + S(46), cy - S(26));
    drawNoteBig(cx - S(52), cy - S(6));
    drawNoteBig(cx + S(42), cy + S(14));
  } else {
    display.fillRect(cx - S(15), cy - S(4), S(10), 3, COL_K);
    display.fillRect(cx + S(5),  cy - S(4), S(10), 3, COL_K);
    display.fillRect(cx - S(5),  cy + S(13), S(11), 3, COL_K);
    display.setTextColor(COL_K);
    display.setFont(&FreeSansBold12pt7b); display.setCursor(cx + S(40), cy - S(24)); display.print("Z");
    display.setFont(&FreeSansBold9pt7b);  display.setCursor(cx + S(54), cy - S(36)); display.print("z");
  }
}

void drawPlayerContent() {
  display.fillScreen(COL_W);
  mascot(100, 50, isPlaying, 1.15f);
  display.drawFastHLine(10, 96, 180, COL_K);
  display.drawRoundRect(2, 108, 58, 88, 8, COL_K);
  display.drawRoundRect(3, 109, 56, 86, 7, COL_K);
  display.fillRect(15, 149, 32, 6, COL_K);
  display.drawRoundRect(140, 108, 58, 88, 8, COL_K);
  display.drawRoundRect(141, 109, 56, 86, 7, COL_K);
  display.fillRect(153, 149, 32, 6, COL_K);
  display.fillRect(166, 136, 6, 32, COL_K);
  char nb[8];
  snprintf(nb, sizeof(nb), "%d", constrain(vol, 0, 100));
  display.setFont(&FreeSansBold18pt7b); display.setTextColor(COL_K);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(nb, 0, 0, &x1, &y1, &w, &h);
  display.setCursor(100 - (int)w / 2 - x1, 146);
  display.print(nb);
  display.drawRect(66, 158, 68, 20, COL_K);
  display.drawRect(67, 159, 66, 18, COL_K);
  display.fillRect(69, 161, (62 * constrain(vol, 0, 100)) / 100, 14, COL_K);
}

void drawPlayer(bool full) {
  if (full) display.setFullWindow(); else display.setPartialWindow(0, 0, 200, 200);
  display.firstPage();
  do { drawPlayerContent(); } while (display.nextPage());
}

// ---------- Wi-Fi ----------
void onWifiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    int r = info.wifi_sta_disconnected.reason;
    Serial.printf("[wifi] deconnecte, raison=%d (%s)\n", r, WiFi.disconnectReasonName((wifi_err_reason_t)r));
    if (r != 8 && r != 36) lastWifiReason = r;
  }
}

void setWifiStatus(const char* prefix) {
  if (lastWifiReason != 0)
    snprintf(statusMsg, sizeof(statusMsg), "%s (%d %s)", prefix, (int)lastWifiReason,
             WiFi.disconnectReasonName((wifi_err_reason_t)lastWifiReason));
  else
    snprintf(statusMsg, sizeof(statusMsg), "%s (statut %d)", prefix, (int)WiFi.status());
}

bool wifiConnect(uint32_t timeoutMs = 20000, int attempts = 3) {
  for (int a = 1; a <= attempts; a++) {
    if (WiFi.status() == WL_CONNECTED) return true;
    Serial.printf("Wi-Fi tentative %d/%d ", a, attempts);
    WiFi.disconnect(true, false);
    delay(300);
    WiFi.mode(WIFI_STA);
    WiFi.persistent(false);
    WiFi.setAutoReconnect(true);
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    WiFi.setSleep(false);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs) { delay(500); Serial.print('.'); }
    if (WiFi.status() == WL_CONNECTED) { Serial.println(String(" ") + WiFi.localIP().toString()); return true; }
    Serial.printf(" ECHEC (raison=%d)\n", (int)lastWifiReason);
  }
  setWifiStatus("Wi-Fi KO");
  return false;
}

// ---------- moOde ----------
int parseState(const char* b) {
  const char* p = strstr(b, "\"state\"");
  if (!p) p = strstr(b, "state");
  if (!p) return -1;
  char tail[28]; strlcpy(tail, p, sizeof(tail));
  for (char* q = tail; *q; q++) *q = tolower((unsigned char)*q);
  if (strstr(tail, "pause") || strstr(tail, "stop")) return 0;
  if (strstr(tail, "play")) return 1;
  return -1;
}

int parseVolume(const char* b) {
  const char* p = strstr(b, "volume");
  if (!p) return -1;
  p += 6;
  for (int k = 0; k < 14 && p[k]; k++)
    if (p[k] >= '0' && p[k] <= '9') return constrain(atoi(p + k), 0, 100);
  return -1;
}

int moodeGet(const char* cmd) {
  mbuf[0] = 0;
  if (WiFi.status() != WL_CONNECTED) { Serial.println("moOde: pas de Wi-Fi"); return -2; }
  char uri[80];
  snprintf(uri, sizeof(uri), "/command/?cmd=%s", cmd);
  WiFiClient c;
  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(5000);
  if (!http.begin(c, MOODE_IP, 80, uri)) return -2;
  int code = http.GET();
  int st = -2;
  if (code == 200) {
    WiFiClient* s = http.getStreamPtr();
    int n = 0; uint32_t t0 = millis();
    while ((http.connected() || s->available()) && n < (int)sizeof(mbuf) - 1 && millis() - t0 < 3000) {
      int a = s->available();
      if (a > 0) n += s->readBytes(mbuf + n, min(a, (int)sizeof(mbuf) - 1 - n));
      else delay(5);
    }
    mbuf[n] = 0;
    st = parseState(mbuf);
  }
  http.end();
  Serial.printf("moOde %s -> HTTP %d, etat %d\n", cmd, code, st);
  return st;
}

void togglePlay() {
  int st = moodeGet("toggle_play_pause");
  if (st >= 0)       isPlaying = (st == 1);
  else if (st == -1) isPlaying = !isPlaying;
  else {
    int r = moodeGet(isPlaying ? "pause" : "play");
    if (r == -2) return;
    isPlaying = (r >= 0) ? (r == 1) : !isPlaying;
  }
}

void readVolume() {
  int st = moodeGet("get_currentsong");
  if (st >= 0) isPlaying = (st == 1);
  int v = parseVolume(mbuf);
  if (v >= 0) vol = v;
}

void changeVolume(int dir) {
  if ((dir > 0 && vol >= 100) || (dir < 0 && vol <= 0)) return;
  char cmd[40];
  snprintf(cmd, sizeof(cmd), "set_volume%%20-%s%%20%d", dir > 0 ? "up" : "dn", VOL_STEP);
  moodeGet(cmd);
  int v = parseVolume(mbuf);
  if (v < 0) { readVolume(); v = vol; }
  vol = v;
}

// ---------- BBC ----------
int fetchNowPlaying() {          // -1 echec, 0 inchange, 1 morceau change
  if (WiFi.status() != WL_CONNECTED) { setWifiStatus("Pas de Wi-Fi"); return -1; }
  secureClient.stop();
  HTTPClient http;
  http.useHTTP10(true);
  http.setReuse(false);
  http.setTimeout(10000);
  if (!http.begin(secureClient, BBC_URL)) { strlcpy(statusMsg, "BBC begin KO", sizeof(statusMsg)); return -1; }
  int code = http.GET();
  Serial.printf("BBC GET -> %d | libre=%u bloc=%u\n", code, ESP.getFreeHeap(),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  if (code != 200) {
    snprintf(statusMsg, sizeof(statusMsg), "BBC HTTP %d", code);
    http.end(); secureClient.stop();
    return -1;
  }
  gdoc.clear();
  DeserializationError err = deserializeJson(gdoc, http.getStream(), DeserializationOption::Filter(gfilter));
  http.end();
  secureClient.stop();
  if (err) { snprintf(statusMsg, sizeof(statusMsg), "JSON: %s", err.c_str()); return -1; }

  JsonArray data = gdoc["data"].as<JsonArray>();
  if (data.isNull() || data.size() == 0) { strlcpy(statusMsg, "BBC: aucune donnee", sizeof(statusMsg)); return -1; }

  Hist tmp[3];
  int n = 0, bestIdx = -1;
  for (JsonObject seg : data) {
    if (n >= 3) break;
    const char* p1 = seg["titles"]["primary"] | "";
    const char* p2 = seg["titles"]["secondary"] | "";
    if (!(p1[0] || p2[0])) continue;
    const char* label = seg["offset"]["label"] | "";
    bool now = seg["offset"]["now_playing"] | false;
    asciiFoldTo(p2[0] ? p2 : p1, tmp[n].title, sizeof(tmp[n].title));
    asciiFoldTo(p2[0] ? p1 : "", tmp[n].artist, sizeof(tmp[n].artist));
    makeAgo(label, now, tmp[n].ago, sizeof(tmp[n].ago));
    if (now && bestIdx < 0) bestIdx = n;
    n++;
  }
  gdoc.clear();
  if (n == 0) { strlcpy(statusMsg, "BBC: pas de titre", sizeof(statusMsg)); return -1; }
  if (bestIdx < 0) bestIdx = 0;
  Serial.printf("BBC: '%s' / '%s'\n", tmp[bestIdx].title, tmp[bestIdx].artist);

  statusMsg[0] = 0;
  bool changed = strcmp(tmp[bestIdx].title, curTitle) != 0 || strcmp(tmp[bestIdx].artist, curArtist) != 0;
  for (int i = 0; i < n; i++) hist[i] = tmp[i];
  histN = n; histBest = bestIdx;
  strlcpy(curTitle, tmp[bestIdx].title, sizeof(curTitle));
  strlcpy(curArtist, tmp[bestIdx].artist, sizeof(curArtist));
  return changed ? 1 : 0;
}

// ---------- Tactile ----------
int i2cScan() {
  int n = 0;
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) n++;
  }
  return n;
}

bool touchRead(int& x, int& y) {
  if (!touchOk) return false;
  Wire.beginTransmission(FT_ADDR); Wire.write(0x02);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)FT_ADDR, 5) != 5) return false;
  uint8_t b[5];
  for (int i = 0; i < 5; i++) b[i] = Wire.read();
  if ((b[0] & 0x0F) == 0) return false;
  int rx = ((b[1] & 0x0F) << 8) | b[2];
  int ry = ((b[3] & 0x0F) << 8) | b[4];
#if TOUCH_SWAP_XY
  int t = rx; rx = ry; ry = t;
#endif
  int px = rx * 200 / TOUCH_MAX_X, py = ry * 200 / TOUCH_MAX_Y;
#if TOUCH_FLIP_X
  px = 199 - px;
#endif
#if TOUCH_FLIP_Y
  py = 199 - py;
#endif
  x = constrain(px, 0, 199);
  y = constrain(py, 0, 199);
  return true;
}

void waitRelease() {
  int a, b; uint32_t t0 = millis();
  while (touchRead(a, b) && millis() - t0 < 2000) delay(20);
}

// ---------- Navigation ----------
void openPlayer() {
  readVolume();
  page = PG_PLAYER;
  drawPlayer(true);
  playerEnd = millis() + PLAYER_MS;
  waitRelease();
}

void closePlayer() { page = PG_MAIN; renderMain(); }

void openHistory() {
  page = PG_HIST;
  renderHistory();
  histEnd = millis() + HISTORY_MS;
  waitRelease();
}

void closeHistory() { page = PG_MAIN; renderMain(); }

void handlePlayerTouch(int tx, int ty) {
  int h = hitTest(tx, ty);
  if (h == HIT_PLAY) togglePlay();
  else if (h == HIT_UP) changeVolume(+1);
  else if (h == HIT_DN) changeVolume(-1);
  else return;
  drawPlayer(false);
  playerEnd = millis() + PLAYER_MS;
}

// ---------- Mise a jour periodique ----------
void doPoll() {
  if (WiFi.status() != WL_CONNECTED) wifiConnect(15000, 1);
  int r = fetchNowPlaying();
  if (r < 0) bbcFails++; else bbcFails = 0;

  int st = moodeGet("get_currentsong");
  bool stateChanged = (st >= 0 && (st == 1) != isPlaying);
  if (stateChanged) isPlaying = (st == 1);
  bool statusChanged = (!curTitle[0]) && strcmp(statusMsg, drawnStatus) != 0;

  if (r == 1) { newScene(); renderMain(); }
  else if (statusChanged || stateChanged) renderMain();

  if (bbcFails >= FAILS_REBOOT) { Serial.println("Echecs persistants : redemarrage"); delay(200); ESP.restart(); }
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.printf("Reset: %d | RAM libre: %u\n", (int)esp_reset_reason(), ESP.getFreeHeap());

  pinMode(BAT_HOLD, OUTPUT); digitalWrite(BAT_HOLD, HIGH);
  pinMode(EPD_PWR, OUTPUT); digitalWrite(EPD_PWR, LOW); delay(50);
  pinMode(BTN_BOOT, INPUT_PULLUP);
  pinMode(BTN_PWR, INPUT_PULLUP);
  pinMode(TP_INT, INPUT_PULLUP);
  pinMode(TP_RST, OUTPUT);
  digitalWrite(TP_RST, LOW);  delay(10);
  digitalWrite(TP_RST, HIGH); delay(150);

  Wire.begin(I2C_SDA, I2C_SCL);
  int n = i2cScan();
  Wire.beginTransmission(FT_ADDR);
  touchOk = (n > 0 && n < 10 && Wire.endTransmission() == 0);
  Serial.printf("Tactile 0x38: %s\n", touchOk ? "OK" : "NON DETECTE");

  SPI.begin(EPD_SCLK, -1, EPD_MOSI, EPD_CS);
  display.init(115200, true, 2, false);
  display.setRotation(0);
  display.setTextWrap(false);

  secureClient.setInsecure();
  gfilter["data"][0]["titles"]["primary"] = true;
  gfilter["data"][0]["titles"]["secondary"] = true;
  gfilter["data"][0]["offset"]["now_playing"] = true;
  gfilter["data"][0]["offset"]["label"] = true;

  WiFi.onEvent(onWifiEvent);
  wifiConnect();
  int st = moodeGet("get_currentsong"); if (st >= 0) isPlaying = (st == 1);
  int r = fetchNowPlaying();
  if (r < 0) bbcFails++;
  newScene();
  renderMain();
  Serial.println("Serial: p l t s r o(player) h(historique) i(scene suivante) m(memoire)");
}

uint32_t lastPoll = 0, lastOpen = 0, playT = 0, bootT = 0, lastMem = 0, lastCheck = 0;
uint32_t pressT = 0, lastAct = 0;
bool playWas = false, bootWas = false, touchDown = false;

void loop() {
  if (Serial.available()) {
    char c = Serial.read();
    if (c == 'p') moodeGet("pause");
    else if (c == 'l') moodeGet("play");
    else if (c == 't') moodeGet("toggle_play_pause");
    else if (c == 's') moodeGet("get_currentsong");
    else if (c == 'r' && page == PG_MAIN) renderMain();
    else if (c == 'o' && page == PG_MAIN) openPlayer();
    else if (c == 'h' && page == PG_MAIN) openHistory();
    else if (c == 'i' && page == PG_MAIN) { sceneId = (sceneId + 1) % N_SCENES; Serial.printf("Scene %d/%d\n", sceneId + 1, N_SCENES); renderMain(); }
    else if (c == 'm') Serial.printf("MEM libre=%u bloc=%u\n", ESP.getFreeHeap(),
                                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  }

  bool pp = (digitalRead(BTN_PWR) == LOW);
  if (pp && !playWas && millis() - playT > 300) {
    playT = millis();
    togglePlay();
    if (page == PG_PLAYER) { drawPlayer(false); playerEnd = millis() + PLAYER_MS; }
    else if (page == PG_MAIN) renderMain();
  }
  playWas = pp;

  bool bp = (digitalRead(BTN_BOOT) == LOW);
  if (bp && !bootWas && millis() - bootT > 300) {
    bootT = millis();
    if (page == PG_PLAYER) closePlayer();
    else if (page == PG_HIST) closeHistory();
    else { doPoll(); lastPoll = millis(); }
  }
  bootWas = bp;

  int tx = 0, ty = 0;
  bool t = touchRead(tx, ty);
  if (page == PG_MAIN) {
    if (t && millis() - lastOpen > 800) {
      if (ty >= BAN_TOP) openHistory(); else openPlayer();
      lastOpen = millis();
      touchDown = false;
    }
  } else if (page == PG_HIST) {
    if (t && millis() - lastOpen > 800) { closeHistory(); lastOpen = millis(); }
    else if ((int32_t)(millis() - histEnd) > 0) { closeHistory(); lastPoll = millis(); }
  } else {
    if (t) {
      if (!touchDown) { touchDown = true; pressT = millis(); lastAct = 0; }
      int h = hitTest(tx, ty);
      bool rep = (h == HIT_UP || h == HIT_DN);
      bool fire = (lastAct == 0) ||
                  (rep && millis() - pressT > REPEAT_DELAY_MS && millis() - lastAct > REPEAT_EVERY_MS);
      if (fire && h != HIT_NONE) {
        lastAct = millis();
        handlePlayerTouch(tx, ty);
        lastAct = millis();
      }
    } else touchDown = false;
    if ((int32_t)(millis() - playerEnd) > 0) { closePlayer(); lastPoll = millis(); }
  }

  if (page == PG_MAIN && millis() - lastPoll > POLL_MS) { lastPoll = millis(); doPoll(); }

  if (millis() - lastMem > 60000) {
    lastMem = millis();
    Serial.printf("MEM libre=%u bloc=%u uptime=%lus\n", ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), millis() / 1000);
  }
  if (page == PG_MAIN && millis() - lastCheck > 60000) {
    lastCheck = millis();
    size_t big = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    if (millis() > REBOOT_AFTER_MS || big < MIN_BLOCK_BYTES) {
      Serial.printf("Reboot preventif (bloc=%u)\n", (unsigned)big);
      delay(200);
      ESP.restart();
    }
  }
  delay(30);
}
