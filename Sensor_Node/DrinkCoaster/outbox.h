// outbox.h
// LINE 訊息的寄件匣：排隊、重試、過期、取消。不碰硬體，電腦上可以先測過。
#pragma once
#include <string.h>
#include "logic.h"

enum MsgKind { MSG_INFO, MSG_ALERT };
enum AlertState { AL_NONE, AL_QUEUED, AL_SENDING, AL_SENT, AL_FAILED };      // 最近一則喝水警示走到哪一步
enum LineFault { LF_NONE, LF_TOKEN, LF_QUOTA, LF_NETWORK };                  // 權杖失效、額度用完、連不上 LINE
enum SendResult { SEND_OK, SEND_GIVE_UP, SEND_RETRY };

struct Msg {
  MsgKind kind; bool silent;          // silent：家人手機不響，只出現在聊天室
  int tries; ms_t madeAt, nextTry;
  char key[40]; char text[640];
};

struct Outbox {
  static const int SIZE = 6;
  Msg box[SIZE];
  int count = 0, netFails = 0;
  LineFault fault = LF_NONE;

  void removeAt(int i) { for (; i < count - 1; i++) box[i] = box[i + 1]; count--; }
  void push(const Msg& m) {
    if (count == SIZE) {                                  // 滿了就丟最舊的一般訊息，警示盡量留著
      int drop = 0;
      for (int i = count - 1; i >= 0; i--) if (box[i].kind == MSG_INFO) drop = i;
      removeAt(drop);
    }
    box[count++] = m;
  }
  void cancelAlerts() { for (int i = 0; i < count; i++) if (box[i].kind == MSG_ALERT) removeAt(i--); }
  // 警示超過 10 分鐘就過時了，其他訊息留 12 小時。回傳 true 代表有警示過期
  bool expire(ms_t now) {
    bool lost = false;
    for (int i = 0; i < count; i++) {
      bool alert = box[i].kind == MSG_ALERT;
      if (now - box[i].madeAt > (alert ? 10 * MINUTE : 12 * HOUR)) { lost |= alert; removeAt(i--); }
    }
    return lost;
  }
  int pick(ms_t now) const {                              // 警示優先，其他照順序
    for (int i = 0; i < count; i++) if (box[i].kind == MSG_ALERT && box[i].nextTry <= now) return i;
    for (int i = 0; i < count; i++) if (box[i].nextTry <= now) return i;
    return -1;
  }
  SendResult result(int i, int code, ms_t now) {
    Msg& m = box[i];
    if (code == 200 || code == 409) { fault = LF_NONE; netFails = 0; removeAt(i); return SEND_OK; }   // 409：上次其實有收到
    if (code == 401 || code == 403) { fault = LF_TOKEN; removeAt(i); return SEND_GIVE_UP; }
    m.tries++;
    if (code == 429) {                                    // 額度用完或太頻繁：隔久一點再試，最多 4 次
      fault = LF_QUOTA;
      if (m.tries >= 4) { removeAt(i); return SEND_GIVE_UP; }
      m.nextTry = now + (MINUTE << m.tries);
      return SEND_RETRY;
    }
    if (code >= 400 && code < 500) { removeAt(i); return SEND_GIVE_UP; }
    if (++netFails >= 3) fault = LF_NETWORK;              // 連不上或 LINE 忙線：5、10、20 … 最久隔 2 分鐘
    int shift = m.tries > 5 ? 5 : m.tries - 1;
    ms_t wait = (5 * SEC) << shift;
    m.nextTry = now + (wait < 2 * MINUTE ? wait : 2 * MINUTE);
    return SEND_RETRY;
  }
};
