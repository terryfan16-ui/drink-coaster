// 喝了沒？ 雲端檢查（Google Apps Script）
// 杯墊會定時來報平安。超過設定的時間沒來（平常 5 分鐘），就由這裡直接傳 LINE 通知家人。
// 報平安不算 LINE 額度；同一次離線只通知一次，一天最多 10 則。
// 裡面有 LINE 權杖，不要把這個專案分享給別人。
var LINE_TOKEN = '你的 LINE API 金鑰';

// 第一次要手動執行這個：開始每分鐘檢查，並傳一則測試訊息
function setup() {
  ScriptApp.getProjectTriggers().forEach(function (t) { ScriptApp.deleteTrigger(t); });
  ScriptApp.newTrigger('check').timeBased().everyMinutes(1).create();
  var code = send_('【杯墊通知】雲端檢查已啟用\n杯墊停電或斷網時，大約 5 分鐘後會通知你。');
  if (code !== 200) throw new Error('LINE 傳送失敗，代碼 ' + code);
}

// 杯墊來報平安
function doPost(e) {
  var b = JSON.parse(e.postData.contents);
  var lock = LockService.getScriptLock();
  lock.waitLock(10000);
  try {
    var now = Date.now(), old = load_();
    // 杯墊自己沒發現斷線（例如 Google 忙線）才由這裡說恢復，其他情況杯墊會自己通知，避免重複
    if (old && !old.off && old.told > 0 && num_(b.link) * 1000 > now - old.at) {
      send_('【杯墊通知】杯墊已恢復連線\n離線：' + clock_(old.at) + '～' + clock_(now));
    }
    save_({ at: now, told: 0, limit: Math.min(3600, Math.max(30, num_(b.limit) || 300)), off: num_(b.off) ? 1 : 0, drinks: num_(b.drinks), goal: num_(b.goal), last: num_(b.last) });
  } finally { lock.releaseLock(); }
  return ContentService.createTextOutput('ok');
}

function doGet() { return ContentService.createTextOutput('杯墊雲端檢查運作中'); }

// 每分鐘自動執行：太久沒報平安就通知，12 小時和 36 小時後再各提醒一次
function check() {
  var end = Date.now() + 48000;
  if (!checkOnce_() || used_('fast') >= 60) return;
  add_('fast');                              // 上台時調短秒數：這一分鐘內每 5 秒看一次，一天最多 60 次
  while (Date.now() < end) { Utilities.sleep(5000); if (!checkOnce_()) return; }
}

// 回傳 true 代表要看得勤一點（秒數調短，而且還沒離線）
function checkOnce_() {
  var lock = LockService.getScriptLock();
  if (!lock.tryLock(5000)) return false;
  try {
    var s = load_();
    if (!s || s.off) return false;           // 正常關機，不用通知
    var gone = Date.now() - s.at;
    var limits = [s.limit * 1000, 12 * 3600000, 36 * 3600000];
    if (s.told >= limits.length || gone < limits[s.told]) return s.limit < 300 && s.told === 0;
    var text = '【杯墊離線】' + (s.told ? '還沒恢復，' : '') + '已經 ' + span_(gone) + '沒有回應'
      + '\n最後連線：' + clock_(s.at)
      + '\n可能是停電、插頭鬆掉或網路斷線，請幫忙看一下。'
      + '\n離線前今天已喝：' + s.drinks + '／' + s.goal + ' 次' + (s.last ? '，上次 ' + clock_(s.last * 1000) : '');
    if (used_('sent') < 10) {
      if (send_(text) >= 500) return false;  // LINE 忙線，下一分鐘再試
      add_('sent');
    }
    s.told++;
    save_(s);
    return false;
  } finally { lock.releaseLock(); }
}

function send_(text) {
  var h = Number(Utilities.formatDate(new Date(), 'Asia/Taipei', 'H'));
  var r = UrlFetchApp.fetch('https://api.line.me/v2/bot/message/broadcast', {
    method: 'post', contentType: 'application/json', muteHttpExceptions: true,
    headers: { Authorization: 'Bearer ' + LINE_TOKEN },
    payload: JSON.stringify({ messages: [{ type: 'text', text: text }], notificationDisabled: h < 8 || h >= 22 })
  });
  return r.getResponseCode();
}
// 今天用了幾次，隔天歸零
function used_(k) { var a = (PropertiesService.getScriptProperties().getProperty(k) || '').split(':'); return a[0] === day_() ? Number(a[1]) : 0; }
function add_(k) { PropertiesService.getScriptProperties().setProperty(k, day_() + ':' + (used_(k) + 1)); }
function day_() { return Utilities.formatDate(new Date(), 'Asia/Taipei', 'yyyyMMdd'); }
function num_(v) { v = Number(v); return isFinite(v) && v > 0 ? v : 0; }
function load_() { return JSON.parse(PropertiesService.getScriptProperties().getProperty('beat') || 'null'); }
function save_(s) { PropertiesService.getScriptProperties().setProperty('beat', JSON.stringify(s)); }
function clock_(ms) { return Utilities.formatDate(new Date(ms), 'Asia/Taipei', 'HH:mm'); }
function span_(ms) {
  if (ms < 90000) return Math.round(ms / 1000) + ' 秒';
  var m = Math.round(ms / 60000);
  return m < 60 ? m + ' 分鐘' : Math.floor(m / 60) + ' 小時' + (m % 60 ? ' ' + (m % 60) + ' 分' : '');
}
