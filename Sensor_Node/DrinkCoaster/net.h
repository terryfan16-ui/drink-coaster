// net.h
// Wi-Fi、網路校時、LINE 推播。全部跑在另一個核心，連網再慢也不會漏掉拿杯。
#pragma once
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <atomic>
#include "esp_timer.h"
#include "outbox.h"
#include "secrets.h"
#ifndef WIFI_SSID2
#define WIFI_SSID2 ""                      // 第二組 Wi-Fi，可以不填
#define WIFI_PASS2 ""
#endif
#ifndef CLOUD_URL
#define CLOUD_URL ""                       // 雲端檢查的網址，沒填就不報平安
#endif

static QueueHandle_t lineQueue = nullptr;
static volatile bool netUp = false;        // Wi-Fi 有連上
static volatile int lineFault = LF_NONE;    // 傳送有沒有問題，會顯示在 OLED
static std::atomic<int> alertState{AL_NONE};
// 報平安時附上的狀態，由主程式每秒更新
static volatile int beatLimit = 300, beatDrinks = 0, beatGoal = 0, cloudCode = 0;
static volatile uint32_t beatLast = 0;
static volatile bool beatOff = false, beatOffDone = false;   // 關機：告訴雲端不用再等我
static volatile int lineCode = 0;          // LINE 最後的回應碼，200 是成功

inline bool wifiConfigured() { return sizeof(WIFI_SSID) > 1; }
inline bool lineConfigured() { return wifiConfigured() && sizeof(LINE_TOKEN) > 1; }
inline bool cloudConfigured() { return wifiConfigured() && sizeof(CLOUD_URL) > 1; }
inline bool timeKnown() { return time(nullptr) > 1700000000; }

// api.line.me 的根憑證 DigiCert Global Root G3（到 2038 年），用來確認對方真的是 LINE
static const char LINE_ROOT_CA[] = R"PEM(
-----BEGIN CERTIFICATE-----
MIICPzCCAcWgAwIBAgIQBVVWvPJepDU1w6QP1atFcjAKBggqhkjOPQQDAzBhMQsw
CQYDVQQGEwJVUzEVMBMGA1UEChMMRGlnaUNlcnQgSW5jMRkwFwYDVQQLExB3d3cu
ZGlnaWNlcnQuY29tMSAwHgYDVQQDExdEaWdpQ2VydCBHbG9iYWwgUm9vdCBHMzAe
Fw0xMzA4MDExMjAwMDBaFw0zODAxMTUxMjAwMDBaMGExCzAJBgNVBAYTAlVTMRUw
EwYDVQQKEwxEaWdpQ2VydCBJbmMxGTAXBgNVBAsTEHd3dy5kaWdpY2VydC5jb20x
IDAeBgNVBAMTF0RpZ2lDZXJ0IEdsb2JhbCBSb290IEczMHYwEAYHKoZIzj0CAQYF
K4EEACIDYgAE3afZu4q4C/sLfyHS8L6+c/MzXRq8NOrexpu80JX28MzQC7phW1FG
fp4tn+6OYwwX7Adw9c+ELkCDnOg/QW07rdOkFFk2eJ0DQ+4QE2xy3q6Ip6FrtUPO
Z9wj/wMco+I+o0IwQDAPBgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBhjAd
BgNVHQ4EFgQUs9tIpPmhxdiuNkHMEWNpYim8S8YwCgYIKoZIzj0EAwMDaAAwZQIx
AK288mw/EkrRLTnDCgmXc/SINoyIJ7vmiI1Qhadj+Z4y3maTD/HMsQmP3Wyr+mt/
oAIwOWZbwmSNuJ5Q3KjVSaLtx9zRSX8XAbjIho9OjIgrqJqpisXRAL34VOKa5Vt8
sycX
-----END CERTIFICATE-----
)PEM";

// script.google.com 的根憑證 GTS Root R1、R4（到 2036 年）
static const char GOOGLE_ROOT_CA[] = R"PEM(
-----BEGIN CERTIFICATE-----
MIIFVzCCAz+gAwIBAgINAgPlk28xsBNJiGuiFzANBgkqhkiG9w0BAQwFADBHMQsw
CQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEU
MBIGA1UEAxMLR1RTIFJvb3QgUjEwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAw
MDAwWjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZp
Y2VzIExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjEwggIiMA0GCSqGSIb3DQEBAQUA
A4ICDwAwggIKAoICAQC2EQKLHuOhd5s73L+UPreVp0A8of2C+X0yBoJx9vaMf/vo
27xqLpeXo4xL+Sv2sfnOhB2x+cWX3u+58qPpvBKJXqeqUqv4IyfLpLGcY9vXmX7w
Cl7raKb0xlpHDU0QM+NOsROjyBhsS+z8CZDfnWQpJSMHobTSPS5g4M/SCYe7zUjw
TcLCeoiKu7rPWRnWr4+wB7CeMfGCwcDfLqZtbBkOtdh+JhpFAz2weaSUKK0Pfybl
qAj+lug8aJRT7oM6iCsVlgmy4HqMLnXWnOunVmSPlk9orj2XwoSPwLxAwAtcvfaH
szVsrBhQf4TgTM2S0yDpM7xSma8ytSmzJSq0SPly4cpk9+aCEI3oncKKiPo4Zor8
Y/kB+Xj9e1x3+naH+uzfsQ55lVe0vSbv1gHR6xYKu44LtcXFilWr06zqkUspzBmk
MiVOKvFlRNACzqrOSbTqn3yDsEB750Orp2yjj32JgfpMpf/VjsPOS+C12LOORc92
wO1AK/1TD7Cn1TsNsYqiA94xrcx36m97PtbfkSIS5r762DL8EGMUUXLeXdYWk70p
aDPvOmbsB4om3xPXV2V4J95eSRQAogB/mqghtqmxlbCluQ0WEdrHbEg8QOB+DVrN
VjzRlwW5y0vtOUucxD/SVRNuJLDWcfr0wbrM7Rv1/oFB2ACYPTrIrnqYNxgFlQID
AQABo0IwQDAOBgNVHQ8BAf8EBAMCAYYwDwYDVR0TAQH/BAUwAwEB/zAdBgNVHQ4E
FgQU5K8rJnEaK0gnhS9SZizv8IkTcT4wDQYJKoZIhvcNAQEMBQADggIBAJ+qQibb
C5u+/x6Wki4+omVKapi6Ist9wTrYggoGxval3sBOh2Z5ofmmWJyq+bXmYOfg6LEe
QkEzCzc9zolwFcq1JKjPa7XSQCGYzyI0zzvFIoTgxQ6KfF2I5DUkzps+GlQebtuy
h6f88/qBVRRiClmpIgUxPoLW7ttXNLwzldMXG+gnoot7TiYaelpkttGsN/H9oPM4
7HLwEXWdyzRSjeZ2axfG34arJ45JK3VmgRAhpuo+9K4l/3wV3s6MJT/KYnAK9y8J
ZgfIPxz88NtFMN9iiMG1D53Dn0reWVlHxYciNuaCp+0KueIHoI17eko8cdLiA6Ef
MgfdG+RCzgwARWGAtQsgWSl4vflVy2PFPEz0tv/bal8xa5meLMFrUKTX5hgUvYU/
Z6tGn6D/Qqc6f1zLXbBwHSs09dR2CQzreExZBfMzQsNhFRAbd03OIozUhfJFfbdT
6u9AWpQKXCBfTkBdYiJ23//OYb2MI3jSNwLgjt7RETeJ9r/tSQdirpLsQBqvFAnZ
0E6yove+7u7Y/9waLd64NnHi/Hm3lCXRSHNboTXns5lndcEZOitHTtNCjv0xyBZm
2tIMPNuzjsmhDYAPexZ3FL//2wmUspO8IFgV6dtxQ/PeEMMA3KgqlbbC1j+Qa3bb
bP6MvPJwNQzcmRk13NfIRmPVNnGuV/u3gm3c
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIICCTCCAY6gAwIBAgINAgPlwGjvYxqccpBQUjAKBggqhkjOPQQDAzBHMQswCQYD
VQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEUMBIG
A1UEAxMLR1RTIFJvb3QgUjQwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAwMDAw
WjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2Vz
IExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjQwdjAQBgcqhkjOPQIBBgUrgQQAIgNi
AATzdHOnaItgrkO4NcWBMHtLSZ37wWHO5t5GvWvVYRg1rkDdc/eJkTBa6zzuhXyi
QHY7qca4R9gq55KRanPpsXI5nymfopjTX15YhmUPoYRlBtHci8nHc8iMai/lxKvR
HYqjQjBAMA4GA1UdDwEB/wQEAwIBhjAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQW
BBSATNbrdP9JNqPV2Py1PsVq8JQdjDAKBggqhkjOPQQDAwNpADBmAjEA6ED/g94D
9J+uHXqnLrmvT/aDHQ4thQEd0dlq7A/Cr8deVl5c1RxYIigL9zC2L7F8AjEA8GE8
p/SgguMh1YQdc4acLa/KNJvxn7kjNuK8YAOdgLOaVsjh4rsUecrNIdSUtUlD
-----END CERTIFICATE-----
)PEM";

// 向雲端報平安。成功時 Google 會轉址到 googleusercontent；轉到登入頁代表部署權限沒設成「所有人」
static int postBeat(uint32_t linkSec, bool off) {
  WiFiClientSecure client;
  client.setCACert(GOOGLE_ROOT_CA);
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(10000);
  if (!http.begin(client, CLOUD_URL)) return -1;
  http.addHeader("Content-Type", "application/json");
  char b[160];
  snprintf(b, sizeof b, "{\"limit\":%d,\"off\":%d,\"link\":%lu,\"drinks\":%d,\"goal\":%d,\"last\":%lu}", (int)beatLimit, off ? 1 : 0, (unsigned long)linkSec, (int)beatDrinks, (int)beatGoal, (unsigned long)beatLast);
  int code = http.POST((uint8_t*)b, strlen(b));
  if (code == 302 && http.getLocation().indexOf("script.googleusercontent.com") >= 0) code = 200;
  http.end();
  return code;
}

static int postLine(const Msg& m) {
  const bool toOne = sizeof(LINE_TO) > 1;            // 沒填收件人就群發給所有加好友的人
  JsonDocument doc;
  if (toOne) doc["to"] = LINE_TO;
  doc["messages"][0]["type"] = "text";
  doc["messages"][0]["text"] = m.text;
  if (m.silent) doc["notificationDisabled"] = true;
  String body;
  serializeJson(doc, body);

  WiFiClientSecure client;
  client.setCACert(LINE_ROOT_CA);
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(8000);
  if (!http.begin(client, toOne ? "https://api.line.me/v2/bot/message/push" : "https://api.line.me/v2/bot/message/broadcast")) return -1;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + LINE_TOKEN);
  http.addHeader("X-Line-Retry-Key", m.key);      // 重送時 LINE 不會重複發
  int code = http.POST(body);
  if (code != 200) Serial.printf("[LINE] %d %s\n", code, code > 0 ? http.getString().c_str() : http.errorToString(code).c_str());
  http.end();
  return code;
}

// 找問題用：印出 LINE 這個月的額度和已用則數
static volatile bool quotaWanted = false;
static void printQuota() {
  for (const char* what : {"quota", "quota/consumption"}) {
    WiFiClientSecure client;
    client.setCACert(LINE_ROOT_CA);
    HTTPClient http;
    http.setConnectTimeout(8000);
    http.setTimeout(8000);
    if (!http.begin(client, String("https://api.line.me/v2/bot/message/") + what)) continue;
    http.addHeader("Authorization", String("Bearer ") + LINE_TOKEN);
    int code = http.GET();
    Serial.printf("[QUOTA] %s: %d %s\n", what, code, code == 200 ? http.getString().c_str() : "");
    http.end();
  }
}

static void makeRetryKey(char* out, size_t n) {
  uint32_t a = esp_random(), b = esp_random(), c = esp_random(), d = esp_random();
  snprintf(out, n, "%08lx-%04lx-4%03lx-%04lx-%04lx%08lx", (unsigned long)a, (unsigned long)(b >> 16), (unsigned long)(b & 0xFFF),
           (unsigned long)((c >> 16 & 0x3FFF) | 0x8000), (unsigned long)(c & 0xFFFF), (unsigned long)d);
}

static volatile int dropWhy = 0;             // 這次連線被拒絕或斷線的原因，0 = 還沒有
static void syncClock() { configTzTime("CST-8", "time.stdtime.gov.tw", "pool.ntp.org"); }

// 兩組 Wi-Fi 輪流試，連得上哪個就用哪個
// 不用內建的自動重連：它一被拒絕就馬上重試，每秒好幾次，iPhone 熱點會一直踢掉。
// 被拒絕過（reset）就先關掉無線電 1 秒，讓熱點忘掉上一次，再重新連。
static void joinWifi(bool second, bool reset = false) {
  WiFi.disconnect(reset); vTaskDelay(pdMS_TO_TICKS(reset ? 1000 : 200));
  if (reset) { WiFi.mode(WIFI_STA); vTaskDelay(pdMS_TO_TICKS(100)); }
  dropWhy = 0;
  if (second) WiFi.begin(WIFI_SSID2, WIFI_PASS2); else WiFi.begin(WIFI_SSID, WIFI_PASS);
}

// 找問題用：印出附近收得到的 Wi-Fi 有幾個，以及自己的兩組在不在
static volatile bool scanWanted = false;
static void scanWifi() {
  WiFi.disconnect(); vTaskDelay(pdMS_TO_TICKS(500));
  int n = WiFi.scanNetworks(false, true), ch[15] = {0};
  Serial.printf("[SCAN] %d networks\n", n);
  for (int i = 0; i < n; i++) {
    if (WiFi.channel(i) < 15) ch[WiFi.channel(i)]++;
    Serial.printf("[SCAN] [%s] channel %d, signal %d dBm\n", WiFi.SSID(i).c_str(), (int)WiFi.channel(i), (int)WiFi.RSSI(i));   // 對名字用
    int which = WiFi.SSID(i) == WIFI_SSID ? 1 : WiFi.SSID(i) == WIFI_SSID2 ? 2 : 0;
    if (which) Serial.printf("[SCAN] network %d found: channel %d, signal %d dBm, security %d\n", which, (int)WiFi.channel(i), (int)WiFi.RSSI(i), (int)WiFi.encryptionType(i));
  }
  for (int c = 1; c < 15; c++) if (ch[c]) Serial.printf("[SCAN] channel %d: %d\n", c, ch[c]);
  WiFi.scanDelete();
}

static void netTask(void*) {
  const bool two = sizeof(WIFI_SSID2) > 1;
  bool second = false;
  WiFi.persistent(false);                      // 密碼已經在程式裡，不用每次連線都寫進快閃記憶體
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {   // 連不上時印出原因，方便找問題
    int why = info.wifi_sta_disconnected.reason;
    if (why != WIFI_REASON_ASSOC_LEAVE && why != WIFI_REASON_STA_LEAVING) dropWhy = why;   // 這兩個是自己斷的
    Serial.printf("[WIFI] disconnected, reason %d %s\n", why, WiFi.disconnectReasonName((wifi_err_reason_t)why));
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t) {
    Serial.printf("[WIFI] connected, signal %d dBm\n", (int)WiFi.RSSI());
  }, ARDUINO_EVENT_WIFI_STA_GOT_IP);
  joinWifi(second);
  syncClock();
  uint32_t downSince = millis(), clockAsk = 0;
  bool hadLink = false;                        // 剛剛還連著
  int fails = 0;
  static Outbox outbox;
  static Msg m;
  bool wasUp = false;
  ms_t linkAt = 0, nextBeat = 0;
  int lastLimit = 0;
  bool lastOff = false;
  for (;;) {
    if (scanWanted) { scanWanted = false; netUp = false; scanWifi(); joinWifi(second); downSince = millis(); }
    netUp = WiFi.status() == WL_CONNECTED;
    if (netUp) { downSince = millis(); hadLink = true; fails = 0; }
    else if (hadLink || dropWhy || millis() - downSince > 12000) {   // 斷線、被拒絕，或 12 秒都沒連上
      bool missing = dropWhy == WIFI_REASON_NO_AP_FOUND;
      if (!hadLink && two && (missing || ++fails >= 3)) { second = !second; fails = 0; }   // 掃不到就換另一組，掃得到就試 3 次
      hadLink = false;
      Serial.printf("[WIFI] trying network %d\n", second ? 2 : 1);
      joinWifi(second, !missing); downSince = millis();
    }

    while (xQueueReceive(lineQueue, &m, 0) == pdTRUE) { makeRetryKey(m.key, sizeof m.key); outbox.push(m); }
    ms_t now = esp_timer_get_time() / 1000;
    if (alertState == AL_NONE) outbox.cancelAlerts();       // 還沒傳出去就喝水了，不用再驚動家人
    if (outbox.expire(now)) alertState = AL_FAILED;
    int i = netUp && timeKnown() ? outbox.pick(now) : -1;   // 憑證要有正確時間才能驗證
    if (i >= 0) {
      bool alert = outbox.box[i].kind == MSG_ALERT;
      int queued = AL_QUEUED;
      if (alert && !alertState.compare_exchange_strong(queued, AL_SENDING)) outbox.cancelAlerts();
      else {
        int code = postLine(outbox.box[i]);
        lineCode = code;
        SendResult r = outbox.result(i, code, esp_timer_get_time() / 1000);
        lineFault = outbox.fault;
        if (alert) alertState = r == SEND_OK ? AL_SENT : r == SEND_RETRY ? AL_QUEUED : AL_FAILED;
        Serial.printf("[LINE] response %d\n", code);
      }
    }
    if (netUp && !wasUp) { linkAt = now; nextBeat = 0; }    // 一連上就先報平安
    if (netUp && !timeKnown() && (!wasUp || millis() - clockAsk > 15000)) { clockAsk = millis(); syncClock(); }   // 開機時沒網路的話，校時會越等越久，連上後要重新要一次
    if (quotaWanted && netUp && timeKnown()) { quotaWanted = false; printQuota(); }
    wasUp = netUp;
    if (i < 0 && cloudConfigured() && netUp && timeKnown() && (now >= nextBeat || lastLimit != beatLimit || lastOff != beatOff)) {
      lastLimit = beatLimit; lastOff = beatOff;
      int code = postBeat((now - linkAt) / 1000, lastOff);
      Serial.printf("[BEAT] %d in %d ms, limit %d s\n", code, (int)(esp_timer_get_time() / 1000 - now), lastLimit);
      if (code == 200 && lastOff) beatOffDone = true;
      if (code != cloudCode) Serial.printf("[CLOUD] response %d\n", code);
      cloudCode = code;
      nextBeat = esp_timer_get_time() / 1000 + (code == 200 ? lastLimit / 3 : lastLimit < 120 || lastOff ? 5 : 30) * SEC;   // 時限內至少報三次，掉一次不會誤報
    }
    vTaskDelay(pdMS_TO_TICKS(200));
  }
}

inline void netBegin() {
  if (!wifiConfigured()) return;
  lineQueue = xQueueCreate(6, sizeof(Msg));
  xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 1, nullptr, 0);
}

inline void sendLine(MsgKind kind, const String& text, bool silent) {
  Serial.println("[MSG] " + text);
  if (!lineConfigured() || !lineQueue) return;
  static Msg m;
  m = Msg();
  m.kind = kind; m.silent = silent; m.madeAt = esp_timer_get_time() / 1000;
  strlcpy(m.text, text.c_str(), sizeof m.text);
  if (kind == MSG_ALERT) alertState = AL_QUEUED;
  if (xQueueSend(lineQueue, &m, 0) != pdTRUE && kind == MSG_ALERT) alertState = AL_FAILED;
}
