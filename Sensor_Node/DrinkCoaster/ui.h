// ui.h
// OLED 128x64 的所有畫面。只用到 drawPixel / fillRect，所以電腦上也能先畫出來檢查。
#pragma once
#include <stdint.h>
#include <stdio.h>
#include "font.h"      // 由畫面上用到的字產生的點陣字

enum Screen { SC_HOME, SC_INTERVAL, SC_HOLD, SC_LIFTED, SC_DRINK, SC_SHORT, SC_LONG,
              SC_REMIND, SC_ALERT, SC_CAL1, SC_CAL2, SC_CAL_BUSY, SC_CAL_OK, SC_CAL_BAD, SC_BTN_FAULT, SC_SPLASH, SC_HOLD_LONG, SC_RESET,
              SC_HOLD_RESET, SC_REPORT, SC_OFFLINE, SC_ONLINE,
              SC_HOLD_REPORT, SC_CHECK, SC_NO_CLOUD, SC_OFF_WAIT, SC_OFF_OK, SC_OFF_FAIL };

struct View {
  Screen screen = SC_HOME;
  bool timeKnown = false; int hour = 0, minute = 0;
  bool wifi = false;                 // 有連上網路
  int intervalMin = 60, intervalIdx = 3, intervalCount = 8;
  int count = 0, goal = 8;
  int sinceMin = -1;                 // 上次喝水幾分鐘前，-1 = 今天還沒喝
  int remainSec = 0;                 // 再多久提醒
  bool night = false, alt = false;   // alt：下排文字輪流換
  int overMin = 0;                   // 已經幾分鐘沒喝
  int liftedSec = 0;
  int holdMs = 0;
  bool lineOk = false;               // 警示已成功送到 LINE
  bool offline = false;              // 斷線超過容許時間
  bool lineBad = false;              // LINE 傳送有問題（權杖、額度、連不上）
  bool faultHigh = false;            // 按鈕接法不合時，讀到的是高電位
  int checkSec = 300, checkIdx = 0;  // 離線多久通知，0 = 關機
  int light = 0;                     // 校正時的即時讀值
};

template <class D> struct Painter {
  D& d;
  explicit Painter(D& x) : d(x) {}

  static uint16_t next(const char*& s) {                 // UTF-8 取一個字
    uint8_t c = (uint8_t)*s++;
    if (c < 0x80) return c;
    if ((c & 0xE0) == 0xC0) { uint16_t r = (c & 0x1F) << 6; return r | (*s++ & 0x3F); }
    uint16_t r = (c & 0x0F) << 12; r |= (*s++ & 0x3F) << 6; return r | (*s++ & 0x3F);
  }
  static const Glyph* find(const Font& f, uint16_t code) {
    int a = 0, b = f.count - 1;
    while (a <= b) { int m = (a + b) / 2; uint16_t c = f.glyphs[m].code; if (c == code) return &f.glyphs[m]; if (c < code) a = m + 1; else b = m - 1; }
    return nullptr;
  }
  static int width(const Font& f, const char* s) { int w = 0; while (*s) { const Glyph* g = find(f, next(s)); if (g) w += g->adv; } return w; }
  void text(const Font& f, int x, int y, const char* s, int color = 1) {
    while (*s) {
      const Glyph* g = find(f, next(s));
      if (!g) continue;
      const uint8_t* p = f.bits + g->off; int stride = (g->w + 7) / 8;
      for (int r = 0; r < g->h; r++) for (int c = 0; c < g->w; c++)
        if (p[r * stride + c / 8] & (0x80 >> (c & 7))) d.drawPixel(x + g->dx + c, y + g->dy + r, color);
      x += g->adv;
    }
  }
  void center(const Font& f, int y, const char* s, int color = 1) { text(f, (128 - width(f, s)) / 2, y, s, color); }
  void right(const Font& f, int y, const char* s, int color = 1) { text(f, 128 - width(f, s), y, s, color); }
  void bar(int y, int h, int num, int den) {              // 進度條
    d.fillRect(0, y, 128, h, 1); d.fillRect(1, y + 1, 126, h - 2, 0);
    if (num > den) num = den;
    d.fillRect(2, y + 2, 124 * num / den, h - 4, 1);
  }
  void title(const char* s) { d.fillRect(0, 0, 128, 17, 1); center(F16, 0, s, 0); }

  static void span(char* b, int n, int min) {             // 幾分鐘 → 「2 時 5 分」
    if (min < 60) snprintf(b, n, "%d 分鐘", min);
    else if (min % 60 == 0) snprintf(b, n, "%d 小時", min / 60);
    else snprintf(b, n, "%d 時 %d 分", min / 60, min % 60);
  }

  void draw(const View& v) {
    char b[48], t[32];
    d.fillRect(0, 0, 128, 64, 0);
    switch (v.screen) {
      case SC_HOME: {
        if (v.timeKnown) snprintf(b, sizeof b, "%02d:%02d", v.hour, v.minute); else snprintf(b, sizeof b, "%s", v.wifi ? "校時中" : "未連網");
        if (v.alt && v.offline) snprintf(b, sizeof b, "離線");
        else if (v.alt && v.lineBad) snprintf(b, sizeof b, "LINE!");
        text(F16, 0, 0, b);
        if (v.intervalMin == 1) snprintf(b, sizeof b, "展示 1 分"); else snprintf(b, sizeof b, "每 %d 分", v.intervalMin);
        right(F16, 0, b);
        snprintf(b, sizeof b, "%d", v.count); snprintf(t, sizeof t, "/ %d 次", v.goal);
        int w = width(F16, "今天") + 8 + width(FNUM, b) + 6 + width(F16, t), x = (128 - w) / 2;
        text(F16, x, 26, "今天"); x += width(F16, "今天") + 8;
        text(FNUM, x, 18, b); x += width(FNUM, b) + 6;
        text(F16, x, 26, t);
        if (v.night) center(F16, 47, "夜間不提醒");
        else if (v.alt && v.intervalMin > 1 && v.remainSec >= 60) {   // 倒數秒數時固定顯示倒數，不輪流換
          if (v.sinceMin < 0) center(F16, 47, "今天還沒喝");
          else if (v.sinceMin == 0) center(F16, 47, "剛剛喝過");
          else { span(t, sizeof t, v.sinceMin); snprintf(b, sizeof b, "上次 %s前", t); center(F16, 47, b); }
        } else {
          if (v.remainSec < 60) snprintf(b, sizeof b, "再 %d 秒提醒", v.remainSec);
          else { span(t, sizeof t, (v.remainSec + 59) / 60); snprintf(b, sizeof b, "再 %s提醒", t); }
          center(F16, 47, b);
        }
        break;
      }
      case SC_INTERVAL: {
        title("提醒間隔");
        snprintf(b, sizeof b, "%d", v.intervalMin);
        const char* u = v.intervalMin == 1 ? "分鐘 展示" : "分鐘";
        int w = width(FNUM, b) + 8 + width(F16, u), x = (128 - w) / 2;
        text(FNUM, x, 20, b); text(F16, x + width(FNUM, b) + 8, 28, u);
        int cell = 128 / v.intervalCount;
        for (int i = 0; i < v.intervalCount; i++) {
          d.fillRect(i * cell + 2, 54, cell - 4, 8, 1);
          if (i > v.intervalIdx) d.fillRect(i * cell + 3, 55, cell - 6, 6, 0);
        }
        break;
      }
      case SC_HOLD:
        title("放開：補記一次");
        center(F16, 22, "滿 3 秒：重新校正");
        bar(48, 12, v.holdMs, 3000);
        break;
      case SC_HOLD_LONG:
        title("放開：重新校正");
        snprintf(b, sizeof b, "再 %d 秒恢復原廠", (10000 - v.holdMs + 999) / 1000);
        center(F16, 22, b);
        bar(48, 12, v.holdMs - 3000, 7000);
        break;
      case SC_HOLD_RESET:
        title("放開：恢復原廠");
        snprintf(b, sizeof b, "再 %d 秒傳報告", (15000 - v.holdMs + 999) / 1000);
        center(F16, 22, b);
        bar(48, 12, v.holdMs - 10000, 5000);
        break;
      case SC_HOLD_REPORT:
        title("放開：傳報告");
        snprintf(b, sizeof b, "再 %d 秒進設定", (18000 - v.holdMs + 999) / 1000);
        center(F16, 22, b);
        bar(48, 12, v.holdMs - 15000, 3000);
        break;
      case SC_CHECK: {
        title(v.checkSec ? "離線多久通知" : "關機後再拔電");
        if (v.checkSec) {
          bool min = v.checkSec >= 60;
          snprintf(b, sizeof b, "%d", min ? v.checkSec / 60 : v.checkSec);
          const char* u = min ? "分鐘" : "秒";
          int w = width(FNUM, b) + 8 + width(F16, u), x = (128 - w) / 2;
          text(FNUM, x, 20, b); text(F16, x + width(FNUM, b) + 8, 28, u);
        } else center(F24, 22, "關機");
        for (int i = 0; i < 5; i++) {
          d.fillRect(i * 25 + 3, 54, 21, 8, 1);
          if (i != v.checkIdx) d.fillRect(i * 25 + 4, 55, 19, 6, 0);
        }
        break;
      }
      case SC_NO_CLOUD: center(F24, 6, "還不能調"); center(F16, 40, "雲端還沒設定"); break;
      case SC_OFF_WAIT: center(F24, 6, "關機中"); center(F16, 40, "先不要拔電"); break;
      case SC_OFF_OK: center(F24, 6, "可以拔電"); center(F16, 40, "按一下重新開機"); break;
      case SC_OFF_FAIL: center(F24, 6, "可以拔電"); center(F16, 40, v.alt ? "拔電會通知家人" : "按一下重新開機"); break;   // 沒網路，沒辦法先跟雲端說
      case SC_REPORT: center(F24, 6, "今日報告"); center(F16, 40, v.offline || !v.wifi ? "連線後自動補傳" : "傳送給家人"); break;
      case SC_OFFLINE: center(F24, 6, "網路斷線"); center(F16, 40, "提醒照常運作"); break;
      case SC_ONLINE: center(F24, 6, "網路恢復"); center(F16, 40, "已重新連上"); break;
      case SC_RESET: center(F24, 6, "恢復原廠"); center(F16, 40, "請放開按鈕"); break;
      case SC_LIFTED:
        if (v.liftedSec > 600) { center(F24, 8, "請放回"); center(F24, 36, "杯墊"); break; }
        title(v.liftedSec > 180 ? "裝水中 不計次" : "杯子拿起");
        snprintf(b, sizeof b, "%d:%02d", v.liftedSec / 60, v.liftedSec % 60);
        center(FNUM, 20, b);
        center(F16, 47, v.liftedSec > 180 ? "放回後重新等待" : v.liftedSec < 3 ? "喝水中" : "放回就記一次");
        break;
      case SC_DRINK:
        center(F24, 2, v.count >= v.goal ? "今天達標！" : "記一次！");
        snprintf(b, sizeof b, "%d", v.count); snprintf(t, sizeof t, "/ %d 次", v.goal);
        { int w = width(FNUM, b) + 6 + width(F16, t), x = (128 - w) / 2; text(FNUM, x, 32, b); text(F16, x + width(FNUM, b) + 6, 40, t); }
        break;
      case SC_SHORT: center(F24, 6, "太快了"); center(F16, 40, "不到 3 秒，不計次"); break;
      case SC_LONG:  center(F24, 6, "不計次"); center(F16, 40, "拿起超過 3 分鐘"); break;
      case SC_REMIND:
        if (v.alt) { d.fillRect(0, 0, 128, 36, 1); center(F24, 4, "該喝水了！", 0); } else center(F24, 4, "該喝水了！");
        span(t, sizeof t, v.overMin); snprintf(b, sizeof b, "已 %s沒喝", t); center(F16, 43, b);
        break;
      case SC_ALERT:
        d.fillRect(0, 0, 128, 64, 1);
        center(F24, 2, "太久沒喝", 0);
        span(t, sizeof t, v.overMin); snprintf(b, sizeof b, "已 %s", t); center(F16, 29, b, 0);
        center(F16, 46, v.lineOk ? "已通知家人" : v.offline ? "斷線 還沒通知" : "請喝幾口水", 0);
        break;
      case SC_SPLASH: center(F24, 6, "喝了沒？"); center(F16, 40, "檢查燈和聲音"); break;
      case SC_CAL1: snprintf(b, sizeof b, "1/2 讀值 %d", v.light); title(b); center(F16, 20, "杯子放在杯墊上"); center(F16, 37, "按一下按鈕"); light(v); break;
      case SC_CAL2: snprintf(b, sizeof b, "2/2 讀值 %d", v.light); title(b); center(F16, 20, "把杯子拿起來"); center(F16, 37, "按一下按鈕"); light(v); break;
      case SC_CAL_BUSY: title("校正"); center(F24, 26, "讀取中"); break;
      case SC_CAL_OK: center(F24, 8, "校正完成"); center(F16, 40, "可以開始用了"); break;
      case SC_CAL_BAD: title("校正失敗"); center(F16, 21, "亮暗差太少"); center(F16, 42, "換亮一點的地方"); break;
      case SC_BTN_FAULT:
        title("按鈕黃線要改");
        center(F16, 21, v.faultHigh ? "按鈕端：GND" : "按鈕端：VCC");
        center(F16, 42, v.faultHigh ? "另一端：藍軌 -" : "另一端：紅軌 +");
        break;
    }
  }
  void light(const View& v) { d.fillRect(0, 57, 128, 6, 1); d.fillRect(1, 58, 126, 4, 0); d.fillRect(1, 58, 126L * v.light / 4095, 4, 1); }
};
