// 喝了沒？ 長輩喝水提醒杯墊  NodeMCU-32S
//
// 按鈕：按一下       提醒間隔換下一段（30、45 … 120、展示 1 分鐘，再回到 30）
//       按住 1 秒放開  補記喝水一次
//       按住 3 秒放開  重新校正杯子
//       按住 10 秒放開 恢復原廠：次數歸零、間隔回到 60 分鐘、重新校正
//       按住 15 秒放開 立刻把今天的報告傳到 LINE
//       按滿 18 秒     設定離線多久通知（5、2、1 分鐘、30 秒）或關機，再按一下換一個
//
// LINE 通知：上線與重開原因、喝水警示（每 2 小時再提醒）、警示解除、
//            斷線恢復、每晚 9 點報告、螢幕沒有回應。停電和斷網由雲端檢查（cloud/Code.gs）通知。
//           晚上 10 點到早上 8 點只傳訊息不響鈴。
//
// 要用到的函式庫：Adafruit SSD1306、Adafruit GFX Library、ArduinoJson
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Preferences.h>
#include "driver/gpio.h"
#include "esp_timer.h"
#include "logic.h"
#include "ui.h"
#include "net.h"

// ---------- 腳位（跟接線圖一樣） ----------
const int PIN_LIGHT = 32, PIN_SDA = 21, PIN_SCL = 22, PIN_BUZZER = 25, PIN_BUTTON = 17;
const int PIN_GREEN = 18, PIN_RED_YELLOW = 23;      // 紅燈和黃燈共用 23
const int GOAL = 8;                                 // 每天目標次數
const bool OLED_UPSIDE_DOWN = true;                 // OLED 反著裝就用 true，正著裝改成 false

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
Painter<Adafruit_SSD1306> painter(oled);
Preferences nvs;
Button button;
Cup cup;
Reminder reminder;

bool oledOk = false;
int intervalIdx = INTERVAL_DEFAULT, pendingIdx = INTERVAL_DEFAULT;
bool settingOpen = false;
ms_t settingUntil = 0;

uint32_t dayDate = 0, reportDate = 0;               // 20261222 這種格式，0 是還不知道
int drinks = 0, drinksSinceBoot = 0, remindsToday = 0, remindsSinceDrink = 0;
uint32_t longestGap = 0, gapFrom = 0, gapTo = 0, lastDrinkEpoch = 0;
bool hasLast = false, synced = false;
ms_t lastDrinkAt = 0, gapBase = 0;

// 通知用的紀錄
Link netLink;
int alertsToday = 0, alertRound = 0;                // 今天送達幾次警示、這一輪是第幾次
bool alertCounted = true;
uint32_t offlineToday = 0, linkLostEpoch = 0;       // 今天斷線幾秒、這次斷線的時間
int drinksAtLost = 0;
int yesterdayDrinks = -1; uint32_t yesterdayDate = 0;
bool resolvePending = false; String resolveText;    // 警示傳出去後喝水了，要補一則解除通知
uint32_t aliveBefore = 0;                           // 上次關機前最後活著的時間
bool reportWanted = false;                          // 按住 15 秒放開要傳報告；還沒校時就等校時後再傳
ms_t lastTouch = 0;                                 // 最後一次有人碰杯子或按鈕
int checkIdx = 0, pendingCheck = 0;                 // 離線多久通知
bool checkOpen = false; ms_t checkUntil = 0, checkSetAt = 0;
bool poweredOff = false; ms_t offAt = 0;
int oledMiss = 0; bool oledReported = false; uint8_t oledAddr = 0x3C;

Screen flashScreen = SC_HOME;
ms_t flashUntil = 0, greenUntil = 0;
bool redraw = true;

enum CalStep { CAL_OFF, CAL_WAIT_DARK, CAL_READ_DARK, CAL_WAIT_LIGHT, CAL_READ_LIGHT };
CalStep calStep = CAL_OFF;
ms_t calTouch = 0;                                  // 校正時最後一次按按鈕
int calSum = 0, calN = 0, calDark = 0, lightRaw = 0;

enum RedYellow { RY_OFF, RY_RED, RY_YELLOW };
struct Note { uint16_t hz, ms; };                  // 一個音：頻率、毫秒

void show(const View& v);
void flash(Screen s, ms_t now, ms_t len);
void noteGap(ms_t now);
void closeSetting(ms_t now);
ms_t nowMs() { return esp_timer_get_time() / 1000; }
ms_t intervalMs() { return INTERVALS[intervalIdx] * MINUTE; }

// ---------- 燈 ----------
void setRedYellow(RedYellow s) {                    // 高電位紅燈亮、低電位黃燈亮、放開腳位都不亮
  static int last = -1;
  if (last == s) return;
  last = s;
  if (s == RY_OFF) { pinMode(PIN_RED_YELLOW, INPUT); return; }
  pinMode(PIN_RED_YELLOW, OUTPUT);
  digitalWrite(PIN_RED_YELLOW, s == RY_RED ? HIGH : LOW);
}

// ---------- 蜂鳴器：不用 delay，照表播放 ----------
const Note TUNE_TICK[] = {{1800, 40}, {0, 0}};
const Note TUNE_DRINK[] = {{1319, 90}, {1760, 140}, {0, 0}};
const Note TUNE_GOAL[] = {{1047, 110}, {1319, 110}, {1568, 110}, {2093, 220}, {0, 0}};
const Note TUNE_REMIND[] = {{2000, 200}, {0, 150}, {2000, 200}, {0, 0}};
const Note TUNE_BAD[] = {{400, 250}, {0, 0}};
const Note* tune = nullptr;
ms_t noteEnd = 0;
void buzz(uint16_t hz) {
  static bool attached = false;
  if (hz) {
    if (!attached) attached = ledcAttach(PIN_BUZZER, hz, 10);
    ledcWriteTone(PIN_BUZZER, hz);
  } else if (attached) { ledcDetach(PIN_BUZZER); pinMode(PIN_BUZZER, INPUT); attached = false; }  // 不響時放開腳位，不會一直耗電
}
void play(const Note* t) { tune = t; noteEnd = 0; }
void updateBuzzer(ms_t now) {
  if (!tune || now < noteEnd) return;
  if (tune->ms == 0) { buzz(0); tune = nullptr; return; }
  buzz(tune->hz);
  noteEnd = now + tune->ms;
  tune++;
}

// ---------- 按鈕 ----------
bool lastUp = true;
bool readButton() {                                 // 兩種按鈕模組都能判斷，原理寫在 logic.h
  gpio_set_pull_mode((gpio_num_t)PIN_BUTTON, GPIO_PULLUP_ONLY);
  delayMicroseconds(30);
  bool up = gpio_get_level((gpio_num_t)PIN_BUTTON);
  gpio_set_pull_mode((gpio_num_t)PIN_BUTTON, GPIO_PULLDOWN_ONLY);
  delayMicroseconds(30);
  bool dn = gpio_get_level((gpio_num_t)PIN_BUTTON);
  lastUp = up;
  return pressedFrom(up, dn);
}

// ---------- 光敏 ----------
// 模組在室內光下的電壓接近 3.3V，超過類比腳能讀的範圍，會一直卡在 4095。
// 打開 32 腳內建的下拉電阻，把電壓拉低一點，才看得到亮暗變化。
int readLight() {
  gpio_set_pull_mode((gpio_num_t)PIN_LIGHT, GPIO_PULLDOWN_ONLY);
  delayMicroseconds(50);
  long sum = 0;
  for (int i = 0; i < 64; i++) sum += analogRead(PIN_LIGHT);
  return sum / 64;
}

// ---------- 存檔：停電重開也接得上 ----------
void saveDay() {
  nvs.putUInt("date", dayDate); nvs.putInt("drinks", drinks); nvs.putInt("reminds", remindsToday);
  nvs.putUInt("gap", longestGap); nvs.putUInt("gapFrom", gapFrom); nvs.putUInt("gapTo", gapTo);
  nvs.putUInt("last", lastDrinkEpoch); nvs.putUInt("report", reportDate);
  nvs.putInt("alerts", alertsToday); nvs.putUInt("offline", offlineToday);
  nvs.putInt("yDrinks", yesterdayDrinks); nvs.putUInt("yDate", yesterdayDate);
  if (timeKnown()) nvs.putUInt("alive", time(nullptr));
}
void loadAll() {
  nvs.begin("coaster", false);
  int minutes = nvs.getInt("interval", 60);
  for (int i = 0; i < INTERVAL_COUNT; i++) if (INTERVALS[i] == minutes) intervalIdx = i;
  dayDate = nvs.getUInt("date", 0); drinks = nvs.getInt("drinks", 0); remindsToday = nvs.getInt("reminds", 0);
  longestGap = nvs.getUInt("gap", 0); gapFrom = nvs.getUInt("gapFrom", 0); gapTo = nvs.getUInt("gapTo", 0);
  lastDrinkEpoch = nvs.getUInt("last", 0); reportDate = nvs.getUInt("report", 0);
  alertsToday = nvs.getInt("alerts", 0); offlineToday = nvs.getUInt("offline", 0);
  yesterdayDrinks = nvs.getInt("yDrinks", -1); yesterdayDate = nvs.getUInt("yDate", 0); aliveBefore = nvs.getUInt("alive", 0);
  checkIdx = nvs.getInt("check", 0);
  if (checkIdx < 0 || checkIdx >= CHECK_COUNT - 1) checkIdx = 0;
  if (nvs.isKey("dark")) cup.calibrate(nvs.getInt("dark"), nvs.getInt("light"));
}

// ---------- 文字 ----------
String span(uint32_t sec) {
  char b[40];
  uint32_t m = sec / 60;
  if (m < 60) snprintf(b, sizeof b, "%lu 分鐘", (unsigned long)m);
  else if (m % 60 == 0) snprintf(b, sizeof b, "%lu 小時", (unsigned long)(m / 60));
  else snprintf(b, sizeof b, "%lu 小時 %02lu 分", (unsigned long)(m / 60), (unsigned long)(m % 60));
  return b;
}
String clockText(uint32_t epoch) {
  time_t t = epoch; struct tm x; localtime_r(&t, &x);
  char b[8]; snprintf(b, sizeof b, "%02d:%02d", x.tm_hour, x.tm_min);
  return b;
}

uint32_t dateOf(time_t t) { struct tm x; localtime_r(&t, &x); return (x.tm_year + 1900) * 10000 + (x.tm_mon + 1) * 100 + x.tm_mday; }
String progress() { return String(drinks) + "／" + String(GOAL) + " 次"; }

// ---------- LINE 通知 ----------
void notify(MsgKind kind, String text) {
  if (isDemo(intervalIdx)) text += "\n※ 展示模式，間隔 1 分鐘";
  int h = 12;
  if (timeKnown()) { time_t t = time(nullptr); struct tm x; localtime_r(&t, &x); h = x.tm_hour; }
  sendLine(kind, text, h < 8 || h >= 22);
}

void notifyBoot(ms_t now) {
  bool again = nvs.getBool("booted", false);
  nvs.putBool("booted", true);
  if (!again) {
    notify(MSG_INFO, "【杯墊通知】杯墊已啟動\n提醒間隔：每 " + String(INTERVALS[intervalIdx]) + " 分鐘\n提醒時段：08:00～21:00\n今日目標：" + String(GOAL) + " 次");
    return;
  }
  const char* why = "重新插電或重開";
  bool abnormal = true;
  switch (esp_reset_reason()) {
    case ESP_RST_BROWNOUT: why = "電壓不穩，請檢查充電頭和 USB 線"; break;
    case ESP_RST_PANIC: case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: why = "程式異常，已自動恢復"; break;
    default: abnormal = false;
  }
  uint32_t t = time(nullptr), last = nvs.getUInt("bootMsg", 0);
  if (abnormal && last && t - last < 1800) return;     // 一直異常重開時，半小時最多通知一次，不洗版
  nvs.putUInt("bootMsg", t);
  uint32_t bootAt = t - now / 1000;
  String s = String("【杯墊通知】杯墊已重新啟動\n原因：") + why;
  if (aliveBefore && aliveBefore < bootAt && bootAt - aliveBefore >= 600) s += "\n停機：大約 " + span(bootAt - aliveBefore) + "，這段時間沒有記錄";
  notify(MSG_INFO, s + "\n今天已喝：" + progress());
}

void notifyAlert(ms_t now) {
  if (alertRound == 0 || alertState == AL_SENT) alertRound++;   // 上一則沒送到的話，這則不算新的一次
  alertCounted = false;
  resolvePending = false;
  String s = "【喝水警示】" + (alertRound > 1 ? "第 " + String(alertRound) + " 次通知，" : String("")) + "已經 " + span((now - reminder.base) / 1000) + "沒喝水";
  s += "\n上次喝水：" + (!hasLast ? String("今天還沒喝") : lastDrinkEpoch ? clockText(lastDrinkEpoch) : span((now - lastDrinkAt) / 1000) + "前");
  s += "\n今天已喝：" + progress() + "，杯墊已提醒 " + String(remindsSinceDrink) + " 次";
  if (cup.lifted) s += "\n杯子目前不在杯墊上，可能忘了放回";
  notify(MSG_ALERT, s + "\n有空可以打個電話確認一下。");
  saveDay();
}

void notifyReport(ms_t now, bool manual) {
  noteGap(now);
  time_t t = time(nullptr); struct tm x; localtime_r(&t, &x);
  char d[16]; snprintf(d, sizeof d, "%d/%d", x.tm_mon + 1, x.tm_mday);
  String s = String("【今日喝水報告】") + d + (manual ? "（到 " + clockText(t) + " 為止）" : String(""));
  s += "\n喝水：" + progress() + (drinks >= GOAL ? "，已達標" : "，還差 " + String(GOAL - drinks) + " 次");
  if (longestGap >= 60) s += "\n最久沒喝：" + span(longestGap) + "（" + clockText(gapFrom) + "～" + clockText(gapTo) + "）";
  s += "\n杯墊提醒：" + String(remindsToday) + " 次，通知家人：" + String(alertsToday) + " 次";
  if (yesterdayDrinks >= 0 && yesterdayDate == dateOf(t - 86400)) {
    int diff = drinks - yesterdayDrinks;
    s += "\n跟昨天比：" + (diff == 0 ? String("一樣") : diff > 0 ? "多 " + String(diff) + " 次" : "少 " + String(-diff) + " 次");
  }
  if (offlineToday >= 60) s += "\n網路斷線：共 " + span(offlineToday);
  notify(MSG_INFO, s);
}

void watchLink(ms_t now) {                          // 斷線當下在 OLED 顯示；恢復後補通知家人
  if (!wifiConfigured()) return;
  LinkEvent e = netLink.update(netUp, now, isDemo(intervalIdx) ? 15 * SEC : 2 * MINUTE);
  if (e == LINK_LOST) {
    linkLostEpoch = timeKnown() ? time(nullptr) - (now - netLink.downAt) / 1000 : 0;
    drinksAtLost = drinks;
    Serial.println("[LINK] lost");
    if (netLink.ever) flash(SC_OFFLINE, now, 4 * SEC);
  } else if (e == LINK_BACK) {
    uint32_t sec = netLink.downFor / 1000;
    offlineToday += sec; saveDay();
    Serial.printf("[LINK] back after %lu s\n", (unsigned long)sec);
    flash(SC_ONLINE, now, 3 * SEC);
    String s = "【杯墊通知】網路已恢復";
    if (linkLostEpoch) s += "\n斷線：" + clockText(linkLostEpoch) + "～" + clockText(time(nullptr)) + "（" + (sec < 60 ? String((int)sec) + " 秒" : span(sec)) + "）";
    int got = drinks > drinksAtLost ? drinks - drinksAtLost : 0;
    s += "\n斷線時杯墊照常運作，" + (got ? "喝了 " + String(got) + " 次水" : String("沒有喝水紀錄"));
    notify(MSG_INFO, s + "\n今天已喝：" + progress());
    if (reminder.level == 2 && (alertState == AL_FAILED || alertState == AL_NONE)) notifyAlert(now);   // 斷線時沒傳成的警示，還沒喝就補傳
  }
}

void watchResolve() {                               // 警示真的送到家人手上，才需要通知「已經喝水了」
  if (alertState == AL_SENT && !alertCounted) { alertCounted = true; alertsToday++; saveDay(); }
  if (!resolvePending || alertState == AL_SENDING) return;
  bool delivered = alertState == AL_SENT;
  resolvePending = false;
  alertState = AL_NONE;                             // 還沒送出去的警示會在這裡取消
  if (delivered) notify(MSG_INFO, resolveText);
}

void watchOled(ms_t now) {                          // 螢幕的線鬆掉：自動重連，並通知一次
  if (oledOk) {
    Wire.beginTransmission(oledAddr);
    oledMiss = Wire.endTransmission() == 0 ? 0 : oledMiss + 1;
    if (oledMiss >= 3) { oledOk = false; oledMiss = 0; Serial.println("[OLED] lost"); }
  } else if (!oledReported && synced && now > 30 * SEC) {
    oledReported = true;
    notify(MSG_INFO, "【杯墊通知】螢幕沒有回應\n燈光、聲音和喝水紀錄照常運作，請檢查螢幕的線。");
  }
}

// ---------- 事件 ----------
void flash(Screen s, ms_t now, ms_t len) { flashScreen = s; flashUntil = now + len; redraw = true; }

void noteGap(ms_t now) {                            // 記下今天最久沒喝的一段
  if (now < gapBase) return;
  uint32_t sec = (now - gapBase) / 1000;
  if (timeKnown() && sec > longestGap) { longestGap = sec; gapTo = time(nullptr); gapFrom = gapTo - sec; }
}

void addDrink(ms_t now, const char* how) {
  noteGap(now);
  drinks++; drinksSinceBoot++; remindsSinceDrink = 0;
  hasLast = true; lastDrinkAt = gapBase = now;
  lastDrinkEpoch = timeKnown() ? time(nullptr) : 0;
  reminder.restart(now);
  if (alertState != AL_NONE) {
    resolvePending = true;
    resolveText = "【杯墊通知】已經喝水了" + (timeKnown() ? "（" + clockText(time(nullptr)) + "）" : String("")) + "\n剛才的警示解除，今天已喝：" + progress();
  }
  alertRound = 0; lastTouch = now;
  saveDay();
  greenUntil = now + 3 * SEC;
  play(drinks == GOAL ? TUNE_GOAL : TUNE_DRINK);
  flash(SC_DRINK, now, 3 * SEC);
  Serial.printf("[DRINK] %s, today %d/%d\n", how, drinks, GOAL);
}

void startCalibration() {
  if (settingOpen) closeSetting(nowMs());           // 剛選好的間隔先存起來
  calStep = CAL_WAIT_DARK; calTouch = nowMs(); redraw = true; Serial.println("[CAL] start");
}

void factoryReset() {                               // 清掉所有存檔再重開，重開後會自動進入校正
  Serial.println("[RESET] factory reset");
  disableLoopWDT();
  buzz(0); tune = nullptr;
  nvs.clear();
  View v; v.screen = SC_RESET; show(v);
  buzz(1200); delay(600); buzz(0);
  ms_t t = nowMs();
  while (nowMs() - t < 1500 || (readButton() && nowMs() - t < 15000)) delay(10);   // 等放開再重開
  ESP.restart();
}

void openCheck(ms_t now) {
  if (!cloudConfigured()) { play(TUNE_BAD); flash(SC_NO_CLOUD, now, 3 * SEC); return; }
  calStep = cup.ready ? CAL_OFF : calStep;
  if (settingOpen) closeSetting(now);
  checkOpen = true; pendingCheck = checkIdx; checkUntil = now + 8 * SEC; redraw = true;
  play(TUNE_DRINK);
}

void closeCheck(ms_t now) {                         // 幾秒沒再按，就用畫面上的選項
  checkOpen = false; redraw = true;
  if (CHECKS[pendingCheck] == 0) {                  // 關機：跟雲端說一聲，之後拔電就不會通知家人
    int queued = AL_QUEUED; alertState.compare_exchange_strong(queued, AL_NONE);   // 還沒傳出去的警示不用傳了
    poweredOff = true; offAt = now; beatOffDone = false; beatOff = true;
    saveDay();                                      // 記下關機時間，下次開機才知道停了多久
    Serial.println("[POWER] off requested");
    return;
  }
  checkIdx = pendingCheck; checkSetAt = now;
  nvs.putInt("check", checkIdx); nvs.putUInt("checkAt", timeKnown() ? time(nullptr) : 0);
  Serial.printf("[CHECK] offline after %d s\n", CHECKS[checkIdx]);
}

void onClick(ms_t now) {
  if (poweredOff) { ESP.restart(); return; }
  if (checkOpen) {
    pendingCheck = (pendingCheck + 1) % CHECK_COUNT;
    checkUntil = now + 4 * SEC; redraw = true; play(TUNE_TICK);
    return;
  }
  redraw = true; lastTouch = now;
  if (calStep == CAL_WAIT_DARK || calStep == CAL_WAIT_LIGHT) {
    calStep = calStep == CAL_WAIT_DARK ? CAL_READ_DARK : CAL_READ_LIGHT;
    calSum = calN = 0; calTouch = now; flashUntil = 0;
    play(TUNE_TICK);
    return;
  }
  if (calStep != CAL_OFF) return;
  pendingIdx = nextInterval(settingOpen ? pendingIdx : intervalIdx);
  settingOpen = true;
  settingUntil = now + 3 * SEC;
  flashUntil = 0;
  play(TUNE_TICK);
  Serial.printf("[INTERVAL] %d min\n", INTERVALS[pendingIdx]);
}

void closeSetting(ms_t now) {                       // 3 秒沒再按，就用畫面上的間隔
  settingOpen = false; redraw = true;
  if (pendingIdx == intervalIdx) return;
  intervalIdx = pendingIdx;
  nvs.putInt("interval", INTERVALS[intervalIdx]);
  reminder.intervalChanged(intervalMs(), now);
  Serial.printf("[INTERVAL] saved %d min\n", INTERVALS[intervalIdx]);
}

void calibrationSample(ms_t now) {
  if (calStep != CAL_READ_DARK && calStep != CAL_READ_LIGHT) return;
  calSum += lightRaw;
  if (++calN < 5) return;
  int avg = calSum / 5;
  redraw = true;
  if (calStep == CAL_READ_DARK) { calDark = avg; calStep = CAL_WAIT_LIGHT; play(TUNE_TICK); Serial.printf("[CAL] dark %d\n", avg); return; }
  Serial.printf("[CAL] light %d\n", avg);
  if (cup.calibrate(calDark, avg)) {
    nvs.putInt("dark", calDark); nvs.putInt("light", avg);
    calStep = CAL_OFF; reminder.restart(now); gapBase = now;
    play(TUNE_DRINK); flash(SC_CAL_OK, now, 2500);
  } else { calStep = CAL_WAIT_DARK; play(TUNE_BAD); flash(SC_CAL_BAD, now, 3000); }
}

void onCup(CupEvent e, ms_t now) {
  if (e == CUP_NONE) return;
  redraw = true; lastTouch = now;
  static const char* NAMES[] = {"", "lifted", "too short", "drink", "too long", "placed"};
  Serial.printf("[CUP] %s\n", NAMES[e]);
  if (e == CUP_DRINK) addDrink(now, "cup");
  else if (e == CUP_TOO_SHORT) flash(SC_SHORT, now, 2 * SEC);
  else if (e == CUP_TOO_LONG) flash(SC_LONG, now, 2 * SEC);
}

// ---------- 每秒檢查：換日、每日報告、提醒 ----------
void everySecond(ms_t now) {
  bool known = timeKnown();
  int hour = 0;
  if (known) {
    time_t t = time(nullptr); struct tm x; localtime_r(&t, &x);
    hour = x.tm_hour;
    uint32_t today = (x.tm_year + 1900) * 10000 + (x.tm_mon + 1) * 100 + x.tm_mday;
    if (today != dayDate) {
      if (dayDate != 0) {                           // 換日歸零；開機後才知道換日的話，保留這次開機喝的
        yesterdayDrinks = synced ? drinks : drinks - drinksSinceBoot; yesterdayDate = dayDate;
        drinks = synced ? 0 : drinksSinceBoot;
        remindsToday = alertsToday = 0; offlineToday = 0; longestGap = gapFrom = gapTo = 0;
        if (drinks == 0) { hasLast = false; lastDrinkEpoch = 0; }
      }
      if (alertState == AL_SENT) alertState = AL_NONE;   // 昨天的警示就算了，今天喝水不用再說解除
      alertRound = 0;
      dayDate = today; saveDay(); redraw = true;
    }
    if (!synced) {                                  // 第一次校時成功：接回停電前的紀錄，並通知上線
      synced = true;
      uint32_t setAt = nvs.getUInt("checkAt", 0);   // 重開後接著算剩下的時間
      if (checkIdx && setAt && (uint32_t)t > setAt) checkSetAt = now - (ms_t)(t - setAt) * 1000;
      if (drinksSinceBoot > 0) lastDrinkEpoch = t - (now - lastDrinkAt) / 1000;
      else if (lastDrinkEpoch && lastDrinkEpoch <= (uint32_t)t) {
        hasLast = true; lastDrinkAt = now - (ms_t)(t - lastDrinkEpoch) * 1000;
        x.tm_hour = 8; x.tm_min = 0; x.tm_sec = 0;
        ms_t open = now - (ms_t)(t - mktime(&x)) * 1000;
        bool longOff = aliveBefore && (uint32_t)t - now / 1000 >= aliveBefore + 600;   // 停機很久的話不知道有沒有喝，從開機重新算
        if (!isDemo(intervalIdx) && hour >= 8 && !longOff) reminder.base = gapBase = lastDrinkAt > open ? lastDrinkAt : open;
      }
      notifyBoot(now);
      saveDay();
    }
    if (hour >= 21 && reportDate != dayDate && (hour == 21 || drinks + remindsToday > 0)) {   // 9 點沒開機的話，開機後補傳
      notifyReport(now, false);
      reportDate = dayDate; saveDay();
    }
    if (reportWanted) { reportWanted = false; notifyReport(now, true); }
    static ms_t aliveAt = 0;                        // 每 5 分鐘記一次時間，重開後才知道停機多久
    if (now - aliveAt >= 5 * MINUTE) { aliveAt = now; nvs.putUInt("alive", time(nullptr)); }
    if (hour < 8 || hour >= 21) gapBase = now + SEC;
  } else {                                          // 沒有網路時間：開機每滿 24 小時當作換日
    static ms_t dayStart = 0;
    if (now - dayStart >= 24 * HOUR) { dayStart = now; drinks = drinksSinceBoot = remindsToday = 0; hasLast = false; saveDay(); }
  }

  watchLink(now);
  watchResolve();
  if (checkIdx && now - checkSetAt >= CHECK_FAST_FOR) {   // 調短只是上台用，忘了改也會自己回來
    checkIdx = 0; nvs.putInt("check", 0); Serial.println("[CHECK] back to 300 s");
  }
  beatLimit = CHECKS[checkIdx];
  beatDrinks = drinks; beatGoal = GOAL; beatLast = hasLast ? lastDrinkEpoch : 0;
  if ((now / 1000) % 5 == 0) watchOled(now);
  if (isDemo(intervalIdx) && !settingOpen && now - lastTouch >= 30 * MINUTE) {   // 展示完忘了改回來：30 分鐘沒人碰就回到 60 分鐘
    intervalIdx = INTERVAL_DEFAULT; nvs.putInt("interval", INTERVALS[intervalIdx]);
    reminder.restart(now); redraw = true;
    Serial.println("[INTERVAL] demo timed out, back to 60 min");
  }

  if (calStep != CAL_OFF && cup.ready && now - calTouch >= 2 * MINUTE) {   // 不小心按到校正：2 分鐘沒動作就用原本的校正
    calStep = CAL_OFF; cup.known = false; redraw = true; Serial.println("[CAL] timed out");
  }
  if (calStep != CAL_OFF || !cup.ready) { reminder.restart(now); return; }
  int before = reminder.level;
  int act = reminder.update(now, intervalMs(), remindNow(known, hour, isDemo(intervalIdx)));
  if (reminder.level != before) { redraw = true; Serial.printf("[REMIND] level %d\n", reminder.level); }
  if (act & ACT_BEEP) { play(TUNE_REMIND); remindsToday++; remindsSinceDrink++; saveDay(); }
  if (act & ACT_ALERT) notifyAlert(now);
}

// ---------- 畫面 ----------
Screen pickScreen(ms_t now) {
  if (button.wiringFault(now) && (!cup.ready || (now / 4000) % 2)) return SC_BTN_FAULT;
  if (now < flashUntil && (flashScreen == SC_CAL_OK || flashScreen == SC_CAL_BAD)) return flashScreen;
  if (poweredOff) return beatOffDone ? SC_OFF_OK : now - offAt < (netUp ? 20 : 5) * SEC ? SC_OFF_WAIT : SC_OFF_FAIL;   // 沒網路就不用等那麼久
  if (checkOpen) return SC_CHECK;
  if (button.heldMs(now) >= BTN_REPORT_MS) return SC_HOLD_REPORT;
  if (button.heldMs(now) >= BTN_RESET_MS) return SC_HOLD_RESET;
  if (button.heldMs(now) >= BTN_LONG_MS) return SC_HOLD_LONG;
  if (calStep == CAL_WAIT_DARK) return SC_CAL1;
  if (calStep == CAL_WAIT_LIGHT) return SC_CAL2;
  if (calStep != CAL_OFF) return SC_CAL_BUSY;
  if (button.heldMs(now) >= 600) return SC_HOLD;
  if (settingOpen) return SC_INTERVAL;
  if (now < flashUntil) return flashScreen;
  if (cup.lifted && cup.timed && (now - cup.liftedAt <= DRINK_MAX || reminder.level == 0)) return SC_LIFTED;
  return reminder.level == 2 ? SC_ALERT : reminder.level == 1 ? SC_REMIND : SC_HOME;
}

void show(const View& v) { if (!oledOk) return; painter.draw(v); oled.display(); }

void drawNow(ms_t now) {
  View v;
  v.screen = pickScreen(now);
  v.timeKnown = timeKnown(); v.wifi = netUp;
  if (v.timeKnown) { time_t t = time(nullptr); struct tm x; localtime_r(&t, &x); v.hour = x.tm_hour; v.minute = x.tm_min; }
  int shown = settingOpen ? pendingIdx : intervalIdx;
  v.intervalMin = INTERVALS[shown]; v.intervalIdx = shown; v.intervalCount = INTERVAL_COUNT;
  v.count = drinks; v.goal = GOAL;
  v.sinceMin = hasLast ? (int)((now - lastDrinkAt) / MINUTE) : -1;
  v.remainSec = (reminder.remaining(now, intervalMs()) + 999) / 1000;
  v.night = !remindNow(v.timeKnown, v.hour, isDemo(intervalIdx));
  v.alt = v.screen == SC_REMIND ? (now / 500) % 2 : (now / 4000) % 2;
  v.overMin = (now - reminder.base) / MINUTE;
  v.liftedSec = (now - cup.liftedAt) / 1000;
  v.holdMs = button.heldMs(now);
  v.lineOk = alertState == AL_SENT;
  v.offline = wifiConfigured() && netLink.lost;
  v.lineBad = lineFault != LF_NONE;
  v.faultHigh = lastUp;
  v.light = lightRaw;
  v.checkIdx = pendingCheck; v.checkSec = CHECKS[pendingCheck];
  show(v);
}

bool findOled() {
  for (uint8_t a : {0x3C, 0x3D}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0 && oled.begin(SSD1306_SWITCHCAPVCC, a, true, false)) {
      Wire.setClock(400000);
      oled.setRotation(OLED_UPSIDE_DOWN ? 2 : 0);
      Serial.printf("[OLED] found at 0x%02X\n", a);
      oledAddr = a;
      return true;
    }
  }
  return false;
}

void selfTest() {                                   // 開機檢查：綠、黃、紅各亮一次，嗶兩聲
  View v; v.screen = SC_SPLASH; show(v);
  digitalWrite(PIN_GREEN, HIGH); delay(400); digitalWrite(PIN_GREEN, LOW);
  setRedYellow(RY_YELLOW); delay(400);
  setRedYellow(RY_RED); delay(400);
  setRedYellow(RY_OFF);
  buzz(2000); delay(120); buzz(0); delay(80); buzz(2000); delay(120); buzz(0);
}

void printStatus(ms_t now) {
  Serial.printf("[STATUS] oled=%d light=%d percent=%d calibrated=%d(%d/%d) cup=%s button=%s fault=%d interval=%d drinks=%d level=%d remain=%llds wifi=%d time=%d line=%d cloud=%d screen=%d heap=%u\n",
    oledOk, lightRaw, cup.percent(lightRaw), cup.ready, cup.dark, cup.light, cup.lifted ? "up" : "down", button.down ? "pressed" : "idle",
    button.wiringFault(now), INTERVALS[intervalIdx], drinks, reminder.level, (long long)(reminder.remaining(now, intervalMs()) / 1000),
    netUp, timeKnown(), lineCode, cloudCode, (int)pickScreen(now), (unsigned)ESP.getFreeHeap());
}

void readSerial(ms_t now) {                         // 序列埠監控可以打字母來測試
  while (Serial.available()) switch (Serial.read()) {
    case 's': printStatus(now); break;
    case 'n': onClick(now); break;                  // 等於按一下按鈕
    case 'd': addDrink(now, "serial"); break;
    case 'c': startCalibration(); break;
    case 'k': openCheck(now); break;                // 等於按滿 18 秒
    case 'r': reportWanted = true; break;       // 等於按住 15 秒放開
    case 'w': scanWanted = true; break;             // 掃描附近的 Wi-Fi
    case 'q': quotaWanted = true; break;            // 查 LINE 這個月用了幾則
    case 't': selfTest(); redraw = true; break;
  }
}

void setup() {
  Serial.begin(115200);
  setRedYellow(RY_OFF);
  pinMode(PIN_GREEN, OUTPUT); digitalWrite(PIN_GREEN, LOW);
  pinMode(PIN_BUZZER, INPUT);
  pinMode(PIN_BUTTON, INPUT);
  pinMode(PIN_LIGHT, INPUT);
  analogReadResolution(12);
  analogRead(PIN_LIGHT);                            // 先讀一次讓腳位設定好，之後再開下拉電阻
  Wire.begin(PIN_SDA, PIN_SCL);
  Serial.println("\n[BOOT] drink coaster");
  loadAll();
  oledOk = findOled();
  if (!oledOk) Serial.println("[OLED] not found, check SDA=P21 SCL=P22 VCC GND");
  selfTest();
  netBegin();
  reminder.restart(nowMs());
  gapBase = nowMs();
  if (!cup.ready) startCalibration();
  enableLoopWDT();                                  // 程式卡住 5 秒會自動重開
}

void loop() {
  static ms_t tBtn = 0, tLight = 0, tSec = 0, tDraw = 0, tOled = 0;
  ms_t now = nowMs();

  if (now - tBtn >= 5) {
    tBtn = now;
    BtnEvent e = button.update(readButton(), now);
    if (e != BTN_NONE) lastTouch = now;
    static int stage = 0;                           // 按到下一段時嘀一聲，不用一直盯著畫面
    ms_t held = button.heldMs(now);
    int s = held >= BTN_REPORT_MS ? 3 : held >= BTN_RESET_MS ? 2 : held >= BTN_LONG_MS ? 1 : 0;
    if (s > stage) play(TUNE_TICK);
    stage = s;
    if (e != BTN_NONE && (poweredOff || (checkOpen && e != BTN_CHECK))) onClick(now);
    else if (e == BTN_CLICK) onClick(now);
    else if (e == BTN_HOLD && calStep == CAL_OFF) addDrink(now, "button");
    else if (e == BTN_HOLD) onClick(now);           // 校正時按久一點也算按一下
    else if (e == BTN_LONG) { play(TUNE_DRINK); startCalibration(); }
    else if (e == BTN_RESET) factoryReset();
    else if (e == BTN_CHECK) openCheck(now);
    else if (e == BTN_REPORT) { play(TUNE_GOAL); flash(SC_REPORT, now, 3 * SEC); reportWanted = true; }
  }
  if (settingOpen && now >= settingUntil && !button.down) closeSetting(now);

  if (checkOpen && button.down && checkUntil < now + 5 * SEC) checkUntil = now + 5 * SEC;   // 按著不放時不倒數，放手後還有 5 秒
  if (checkOpen && now >= checkUntil && !button.down) closeCheck(now);
  if (poweredOff) {                                 // 關機後只剩畫面和按鈕
    digitalWrite(PIN_GREEN, LOW); setRedYellow(RY_OFF); updateBuzzer(now);
    bool dark = now - offAt >= 5 * MINUTE;                      // 5 分鐘後關掉螢幕，沒網路也一樣
    if (redraw || now - tDraw >= 500) {
      tDraw = now; redraw = false;
      if (!dark) drawNow(now); else if (oledOk) { oled.clearDisplay(); oled.display(); }
    }
    readSerial(now);
    delay(1);
    return;
  }

  if (now - tLight >= 100) {
    tLight = now;
    lightRaw = readLight();
    if (calStep == CAL_OFF) onCup(cup.update(lightRaw, now), now); else calibrationSample(now);
  }
  if (now - tSec >= 1000) { tSec = now; everySecond(now); }

  digitalWrite(PIN_GREEN, now < greenUntil ? HIGH : LOW);
  setRedYellow(reminder.level == 2 ? RY_RED : (reminder.level == 1 && (now / 500) % 2) ? RY_YELLOW : RY_OFF);
  updateBuzzer(now);
  readSerial(now);

  ms_t every = button.heldMs(now) >= 600 || calStep != CAL_OFF ? 100 : 500;
  if (redraw || now - tDraw >= every) { tDraw = now; redraw = false; drawNow(now); }
  if (!oledOk && now - tOled >= 3000) { tOled = now; oledOk = findOled(); redraw = oledOk; }
  delay(1);
}
