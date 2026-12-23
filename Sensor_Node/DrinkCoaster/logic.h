// logic.h
// 喝了沒？的判斷規則。這個檔案不碰任何硬體，所以可以在電腦上先測過。
#pragma once
#include <stdint.h>

typedef int64_t ms_t;                       // 毫秒，用 64 位元，開機再久也不會歸零
static const ms_t SEC = 1000, MINUTE = 60 * SEC, HOUR = 60 * MINUTE;

// ---------- 提醒間隔：按一下就換下一段 ----------
static const int INTERVALS[] = {1, 30, 45, 60, 75, 90, 105, 120};   // 分鐘，1 是展示模式
static const int INTERVAL_COUNT = 8;
static const int INTERVAL_DEFAULT = 3;      // 60 分鐘
inline int nextInterval(int i) { return (i + 1) % INTERVAL_COUNT; }
inline bool isDemo(int i) { return INTERVALS[i] == 1; }

// ---------- 離線多久要通知：按滿 18 秒進設定，按一下換一個，0 是關機 ----------
static const int CHECKS[] = {300, 120, 60, 30, 0};
static const int CHECK_COUNT = 5;
static const ms_t CHECK_FAST_FOR = 30 * MINUTE;       // 調短只維持 30 分鐘，之後回到 5 分鐘

// ---------- 按鈕：短按；按住 1、3、10、15 秒放開各有功能；按滿 18 秒 ----------
enum BtnEvent { BTN_NONE, BTN_CLICK, BTN_HOLD, BTN_LONG, BTN_RESET, BTN_REPORT, BTN_CHECK };
static const ms_t BTN_DEBOUNCE = 30, BTN_HOLD_MS = 800, BTN_LONG_MS = 3000, BTN_RESET_MS = 10000, BTN_REPORT_MS = 15000, BTN_CHECK_MS = 18000;

struct Button {
  bool down = false, lastRaw = false, fired = false, everIdle = false;
  ms_t changedAt = 0, downAt = 0;

  BtnEvent update(bool raw, ms_t now) {
    if (raw != lastRaw) { lastRaw = raw; changedAt = now; }
    if (now - changedAt >= BTN_DEBOUNCE) {
      if (!raw) everIdle = true;
      if (raw && !down && everIdle) { down = true; fired = false; downAt = changedAt; }
      else if (!raw && down) {
        down = false;
        if (fired) return BTN_NONE;
        ms_t held = changedAt - downAt;
        return held >= BTN_REPORT_MS ? BTN_REPORT : held >= BTN_RESET_MS ? BTN_RESET : held >= BTN_LONG_MS ? BTN_LONG : held >= BTN_HOLD_MS ? BTN_HOLD : BTN_CLICK;
      }
    }
    if (down && !fired && lastRaw && now - downAt >= BTN_CHECK_MS) { fired = true; return BTN_CHECK; }
    return BTN_NONE;
  }
  ms_t heldMs(ms_t now) const { return (down && !fired) ? now - downAt : 0; }
  // 開機 5 秒內從來沒有「放開」過，代表模組種類和接法不合
  bool wiringFault(ms_t now) const { return !everIdle && now >= 5 * SEC; }
};

// 按鈕只接兩條線，模組又有兩種。內建電阻先往上拉讀一次、再往下拉讀一次：
// 沒按時腳位是空的，兩次會不同；按下時接到 GND 或 3V3，兩次會相同。
inline bool pressedFrom(bool readPullUp, bool readPullDown) { return readPullUp == readPullDown; }

// ---------- 杯子：暗是放著，亮是拿起 ----------
enum CupEvent { CUP_NONE, CUP_LIFTED, CUP_TOO_SHORT, CUP_DRINK, CUP_TOO_LONG, CUP_PLACED };
static const ms_t DRINK_MIN = 3 * SEC, DRINK_MAX = 3 * MINUTE, PUT_BACK = 10 * MINUTE;
static const int CAL_MIN_DIFF = 30;         // 暗、亮讀值至少要差這麼多（室內光變化很小）

struct Cup {
  int dark = 0, light = 0;
  bool ready = false, known = false, lifted = false, timed = false;
  uint8_t streak = 0;
  ms_t firstAt = 0, liftedAt = 0;

  bool calibrate(int d, int l) {
    int diff = l > d ? l - d : d - l;
    if (diff < CAL_MIN_DIFF) return false;
    dark = d; light = l; ready = true; known = false; streak = 0;
    return true;
  }
  // 0 = 跟校正時的「暗」一樣，100 = 跟「亮」一樣；哪一邊數值大都可以
  int percent(int raw) const { return ready ? (int)((long)(raw - dark) * 100 / (light - dark)) : 0; }

  CupEvent update(int raw, ms_t now) {
    if (!ready) return CUP_NONE;
    int p = percent(raw);
    if (!known) { known = true; lifted = p >= 50; liftedAt = now; timed = false; return CUP_NONE; }
    bool flip = lifted ? p <= 35 : p >= 65;           // 中間上下各留 15%
    if (!flip) { streak = 0; return CUP_NONE; }
    if (streak == 0) firstAt = now;
    if (++streak < 3) return CUP_NONE;                // 連續 3 次才算數，避免閃一下就誤判
    streak = 0;
    lifted = !lifted;
    if (lifted) { liftedAt = firstAt; timed = true; return CUP_LIFTED; }
    if (!timed) return CUP_PLACED;                    // 開機時杯子就不在，不知道拿起多久
    ms_t up = firstAt - liftedAt;
    return up < DRINK_MIN ? CUP_TOO_SHORT : up <= DRINK_MAX ? CUP_DRINK : CUP_TOO_LONG;
  }
};

// ---------- 兩級提醒 ----------
static const int ACT_BEEP = 1, ACT_ALERT = 2;
struct Reminder {
  ms_t base = 0, lastBeep = 0, lastAlert = 0;
  int level = 0;

  void restart(ms_t now) { base = now; level = 0; }
  // 換間隔時，如果照新間隔早就超時，就從現在重新算，不會一按就亮紅燈
  void intervalChanged(ms_t interval, ms_t now) { if (now - base >= interval) restart(now); }

  // active：現在是不是提醒時段。非提醒時段一直重設起點，所以早上 8 點從 0 開始算
  int update(ms_t now, ms_t interval, bool active) {
    if (!active) { restart(now); return 0; }
    ms_t gone = now - base;
    int want = gone >= 2 * interval ? 2 : gone >= interval ? 1 : 0;
    int act = 0;
    if (want > level) {
      act |= ACT_BEEP; lastBeep = now;
      if (want == 2) { act |= ACT_ALERT; lastAlert = now; }
    } else if (want > 0) {
      ms_t again = 10 * MINUTE < interval / 2 ? 10 * MINUTE : interval / 2;
      if (now - lastBeep >= again) { act |= ACT_BEEP; lastBeep = now; }
      if (want == 2 && interval > MINUTE && now - lastAlert >= 2 * HOUR) { act |= ACT_ALERT; lastAlert = now; }
    }
    level = want;
    return act;
  }
  ms_t remaining(ms_t now, ms_t interval) const { ms_t r = base + interval - now; return r > 0 ? r : 0; }
};

// ---------- 網路有沒有斷 ----------
// 短暫斷一下不算，超過 tolerance 才當作斷線；恢復時回報一次，downAt、downFor 是斷線起點和長度
enum LinkEvent { LINK_NONE, LINK_LOST, LINK_BACK };
struct Link {
  bool up = false, lost = false, ever = false;
  ms_t downAt = 0, downFor = 0;
  LinkEvent update(bool online, ms_t now, ms_t tolerance) {
    if (online) {
      if (!up) downFor = now - downAt;
      bool back = lost && ever;                         // 開機後第一次連上不算「恢復」
      up = ever = true; lost = false;
      return back ? LINK_BACK : LINK_NONE;
    }
    if (up) { up = false; downAt = now; }
    if (!lost && now - downAt >= tolerance) { lost = true; return LINK_LOST; }
    return LINK_NONE;
  }
};

// 08:00 到 21:00 才提醒；還不知道時間（沒連網）或展示模式就一律提醒
inline bool remindNow(bool timeKnown, int hour, bool demo) { return demo || !timeKnown || (hour >= 8 && hour < 21); }
