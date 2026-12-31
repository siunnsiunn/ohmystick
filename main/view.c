#include "view.h"

#include <stdio.h>
#include <string.h>

#include "stick_msg.h"

#define TALK_HINT "按住說 或按一下開始"
#define STOP_HINT "放開 或再按一下結束"

// Copies whole characters only: a cut in the middle of a Chinese character would print rubbish.
static void put(char *d, size_t n, const char *s)
{
    size_t i = 0;
    while (s && s[i]) {
        size_t w = 1;
        while ((s[i + w] & 0xC0) == 0x80) w++;
        if (i + w >= n) break;
        memcpy(d + i, s + i, w);
        i += w;
    }
    memset(d + i, 0, n - i);                       // two equal views are equal byte for byte
}
#define PUT(f, s) put(v->f, sizeof(v->f), s)

static void say(view_t *v, tone_t tone, art_t art, const char *word, const char *l1, const char *l2)
{
    v->tone = (uint8_t)tone; v->art = (uint8_t)art;
    PUT(word, word); PUT(line1, l1); PUT(line2, l2);
}

static void start(view_t *v, const char *title)
{
    memset(v, 0, sizeof(*v));
    PUT(title, title); PUT(front, "說話"); PUT(side, "選單");
}

static void recording(view_t *v, int limit_s)
{
    say(v, TONE_REC, ART_REC, "錄音中", STOP_HINT, "");
    PUT(front, "結束"); PUT(side, "");
    v->limit_s = (uint8_t)limit_s;
    v->meter = true;
}

void view_usb(const view_in_t *in, view_t *v)
{
    start(v, "USB麥克風");
    PUT(front, "快捷鍵");
    if (!in->codec_ready)      say(v, TONE_BAD, ART_CROSS, "收不到音", "麥克風沒有啟動", "按側邊電源鍵重開");
    else if (in->flat)         say(v, TONE_WARN, ART_FLAT, "平放靜音", "平放時不收音", "拿起來就能說");
    else if (in->usb_muted)    say(v, TONE_WARN, ART_ALERT, "已靜音", "電腦把麥克風關了", "請在電腦上打開");
    else                     { say(v, TONE_CALM, ART_MIC, "可以說話", "電腦選 StickS3-Mic", "按住前鍵3秒回選單"); v->meter = true; }
}

static void no_room(const view_in_t *in, view_t *v)
{
    switch (in->room) {
    case INBOX_ROOM_MISSING:
        say(v, TONE_BAD, ART_CROSS, "不能存", "棒子裡沒有存放區", "請用電腦重裝程式");
        PUT(front, "");
        break;
    case INBOX_ROOM_FULL:
        say(v, TONE_BAD, ART_ALERT, "存滿了", "", "連上電腦會自動清空");
        snprintf(v->line1, sizeof(v->line1), "%d 筆都還沒傳出去", in->slots);
        PUT(front, "");
        break;
    default:
        say(v, TONE_WARN, ART_DOTS, "整理中", "正在清出空間", "過幾秒再按一次");
        break;
    }
}

static void pending_line(const view_in_t *in, view_t *v, bool linked)
{
    if (in->pending > 0) snprintf(v->line2, sizeof(v->line2), linked ? "還有 %d 筆要傳" : "%d 筆等電腦連線", in->pending);
}

// What happens on the stick itself is the same on every voice screen. false = nothing of that now.
static bool local_state(const view_in_t *in, view_t *v)
{
    switch (in->bt) {
    case BTMIC_UI_REC_OFF:
        recording(v, INBOX_MAX_FRAMES / 50);
        PUT(line2, "先存在棒子裡");
        return true;
    case BTMIC_UI_SAVED:
        say(v, TONE_OK, ART_CHECK, "已存好", "", "連上電腦會自動傳");
        snprintf(v->line1, sizeof(v->line1), "棒子裡有 %d 筆", in->pending);
        return true;
    case BTMIC_UI_SHORT:
        say(v, TONE_WARN, ART_ALERT, "太短了", "這段沒有存下來", "按久一點再說");
        return true;
    case BTMIC_UI_FULL:
        no_room(in, v);
        return true;
    default:
        return false;
    }
}

// `later`: this computer takes stored notes, so the recording really is sent again without any help.
static void unsure(view_t *v, bool later) { say(v, TONE_WARN, ART_ALERT, "沒有回音", "錄音已留在棒子裡", later ? "連上後會自動再傳" : "請先看電腦有沒有"); }

static void kept(view_t *v, int count, const char *what)
{
    say(v, TONE_OK, ART_CHECK, what, "", "");
    if (count > 0) snprintf(v->line1, sizeof(v->line1), "今天第 %d 筆", count > 999 ? 999 : count);
}

// Why a live take did not end up as text. The stick knows best whether it lay on the table.
static void failed(view_t *v, int outcome, bool flat, bool later)
{
    if (flat)                            say(v, TONE_WARN, ART_FLAT, "平放靜音", "平放時不收音", "拿起來再說一次");
    else if (outcome == OUT_NOT_PASTED)  say(v, TONE_WARN, ART_ALERT, "沒貼上", "文字已在電腦上", "在電腦按貼上");
    else if (outcome == OUT_FAILED)      say(v, TONE_WARN, ART_ALERT, "轉寫失敗", "錄音已留在棒子裡", later ? "會自動再傳一次" : "請再說一次");
    else                                 say(v, TONE_WARN, ART_ALERT, "沒聽到", "錄音裡沒有說話聲", "靠近一點再說一次");
}

static void ready_live(const view_in_t *in, view_t *v, art_t art)
{
    if (in->flat) say(v, TONE_WARN, ART_FLAT, "平放靜音", "平放時不收音", "拿起來就能說");
    else          say(v, TONE_CALM, art, "請說話", TALK_HINT, "文字貼到游標位置");
}

static void recording_live(const view_in_t *in, view_t *v)
{
    recording(v, 60);
    if (in->flat) { say(v, TONE_WARN, ART_FLAT, "平放中", "現在沒有收音", "拿起來繼續說"); v->meter = false; }
}

static void bluetooth_trouble(const view_in_t *in, view_t *v)      // no Mac over Bluetooth: why
{
    char s[40];
    if (in->ble_up) {
        say(v, TONE_WAIT, ART_DOTS, "快好了", "藍牙已連上", "請打開電腦的 btmic");
    } else if (in->ble == 98) {
        say(v, TONE_WARN, ART_ALERT, "配對失敗", "電腦沒有配對成功", "在狀態頁長按前鍵");
    } else if (in->ble >= 90) {
        snprintf(s, sizeof(s), "藍牙沒有啟動 (%d)", in->ble);
        say(v, TONE_BAD, ART_CROSS, "藍牙故障", s, "按側邊電源鍵重開");
    } else if (in->pair == 2) {
        say(v, TONE_WAIT, ART_DOTS, "等待配對", "到電腦的藍牙設定選", in->ble_name);
    } else {
        say(v, TONE_WAIT, ART_DOTS, "找電腦中", "請打開電腦的 btmic", "先說也會存起來");
    }
}

void view_note(const view_in_t *in, view_t *v)
{
    start(v, "語音筆記");
    if (local_state(in, v)) return;
    bool linked = in->over_wifi ? in->wf == WIFIMIC_UI_READY && in->wfinfo.stores_notes
                                : in->bt != BTMIC_UI_NOLINK;
    bool sending = in->over_wifi ? in->wfinfo.uploading : in->bt == BTMIC_UI_SYNC;
    if (sending) {
        say(v, TONE_WAIT, ART_DOTS, "傳送中", "正在傳到電腦", "");
        pending_line(in, v, true);
        return;
    }
    bool refuses = in->over_wifi && in->wf == WIFIMIC_UI_READY && !in->wfinfo.stores_notes;     // connected, but not to a note taker
    if (in->room == INBOX_ROOM_MISSING || in->room == INBOX_ROOM_FULL) {
        no_room(in, v);
        if (refuses && in->room == INBOX_ROOM_FULL) PUT(line2, "請開啟電腦的收筆記");
        return;
    }
    if (!in->over_wifi) {
        switch (in->bt) {
        case BTMIC_UI_BUSY:   say(v, TONE_WAIT, ART_DOTS, "轉寫中", "電腦已經收到", ""); pending_line(in, v, true); return;
        case BTMIC_UI_KEPT:   kept(v, in->btres.count, "已送達"); PUT(line2, "文字已存進電腦"); return;
        case BTMIC_UI_DONE:   kept(v, 0, "已送達"); PUT(line1, "文字已存進電腦"); return;
        case BTMIC_UI_ERR:    say(v, TONE_WARN, ART_ALERT, "沒送成", "錄音還在棒子裡", "會自動再傳一次"); return;
        case BTMIC_UI_UNSURE: unsure(v, true); return;
        default: break;
        }
    }
    say(v, TONE_CALM, ART_NOTE, "請說話", TALK_HINT, linked ? "電腦已連線" : "沒有電腦也能錄");
    if (refuses && in->pending > 0)
        PUT(line2, "電腦未開啟收筆記");
    else pending_line(in, v, linked);
}

void view_live(const view_in_t *in, view_t *v)
{
    start(v, "藍牙聽寫");
    if (local_state(in, v)) return;
    switch (in->bt) {
    case BTMIC_UI_REC:    recording_live(in, v); break;
    case BTMIC_UI_BUSY:   say(v, TONE_WAIT, ART_DOTS, "轉寫中", "電腦正在轉成文字", ""); break;
    case BTMIC_UI_SYNC:   say(v, TONE_WAIT, ART_DOTS, "傳送中", "正在傳到電腦", ""); pending_line(in, v, true); break;
    case BTMIC_UI_KEPT:   kept(v, in->btres.count, "已記下"); break;
    case BTMIC_UI_DONE:   kept(v, 0, "完成"); PUT(line1, "文字已貼到電腦"); break;
    case BTMIC_UI_ERR:    failed(v, in->btres.outcome, in->btres.flat, true); break;
    case BTMIC_UI_UNSURE: unsure(v, true); break;
    case BTMIC_UI_READY:  ready_live(in, v, ART_MIC); break;
    default:              bluetooth_trouble(in, v); break;
    }
}

bool view_wifi_needs_setup(const view_in_t *in)
{
    return (in->wf == WIFIMIC_UI_WIFI && in->wfinfo.why != WIFIMIC_WHY_NONE) || (in->wf == WIFIMIC_UI_PEER && in->wfinfo.key_mismatch);
}

void view_wifi(const view_in_t *in, view_t *v)
{
    char s[40];
    start(v, "Wi-Fi聽寫");
    if (local_state(in, v)) return;
    if (view_wifi_needs_setup(in)) PUT(side, "設定");
    switch (in->wf) {
    case WIFIMIC_UI_SETUP:
        v->qr = true;
        PUT(title, "用手機相機掃描");
        say(v, TONE_CALM, ART_NONE, "", in->wfinfo.ssid, in->wfinfo.ap_pass);
        PUT(front, "");
        break;
    case WIFIMIC_UI_SAVED:
        say(v, TONE_OK, ART_CHECK, "已儲存", "正在重新開機", "會自動回到這裡");
        PUT(front, ""); PUT(side, "");
        break;
    case WIFIMIC_UI_WIFI:
        if (in->wfinfo.why == WIFIMIC_WHY_PASSWORD) {
            say(v, TONE_WARN, ART_ALERT, "密碼不對", in->wfinfo.ssid, "按側鍵重新設定");
        } else if (in->wfinfo.why == WIFIMIC_WHY_NOT_FOUND) {
            say(v, TONE_WARN, ART_ALERT, "找不到網路", in->wfinfo.ssid, "靠近一點 或按側鍵換");
        } else if (in->wfinfo.why == WIFIMIC_WHY_OTHER) {
            snprintf(s, sizeof(s), "路由器拒絕 (%d)", in->wfinfo.code);
            say(v, TONE_WARN, ART_ALERT, "連不上", s, "會再試 或按側鍵換");
        } else {
            say(v, TONE_WAIT, ART_DOTS, "連線中", in->wfinfo.ssid, "先說也會存起來");
        }
        break;
    case WIFIMIC_UI_PEER:
        if (in->wfinfo.key_mismatch) say(v, TONE_WARN, ART_ALERT, "配對碼不同", "電腦和棒子填的不一樣", "按側鍵重新設定");
        else                         say(v, TONE_WAIT, ART_DOTS, "找電腦中", "打開電腦的接收程式", "要連同一個 Wi-Fi");
        break;
    case WIFIMIC_UI_READY:
        ready_live(in, v, ART_MIC);
        if (in->wfres.prev_fail)          { v->tone = TONE_WARN; PUT(line2, "上一筆沒成 請看電腦"); }
        else if (in->wfinfo.uploading)    PUT(line2, "正在補傳存的錄音");
        break;
    case WIFIMIC_UI_REC:    recording_live(in, v); break;
    case WIFIMIC_UI_BUSY:   say(v, TONE_WAIT, ART_DOTS, "轉寫中", "電腦正在轉成文字", ""); break;
    case WIFIMIC_UI_DONE:   kept(v, 0, "完成"); PUT(line1, "文字已貼到電腦"); break;
    case WIFIMIC_UI_KEPT:
        kept(v, in->wfres.count, "已記下");
        v->picture = in->picture;
        if (in->wfres.prev_fail && !in->picture) PUT(line2, "上一筆沒成 請看電腦");
        break;
    case WIFIMIC_UI_ERR:    failed(v, in->wfres.outcome, in->wfres.flat, in->wfinfo.stores_notes); break;
    case WIFIMIC_UI_UNSURE: unsure(v, in->wfinfo.stores_notes); break;
    default:                say(v, TONE_WAIT, ART_DOTS, "啟動中", "正在打開 Wi-Fi", ""); break;
    }
}

void view_slide(const view_in_t *in, view_t *v)
{
    start(v, "簡報翻頁");
    PUT(front, "下一頁"); PUT(side, "上一頁");
    if (in->ble_up)            say(v, TONE_CALM, ART_ARROW, "可以翻頁", "按住前鍵3秒", "回到選單");
    else {
        bluetooth_trouble(in, v);
        if (v->tone == TONE_WAIT && in->pair != 2) { PUT(line1, "請打開電腦的藍牙"); PUT(line2, "按住前鍵3秒回選單"); }
    }
}

void view_setup(const view_in_t *in, view_t *v)
{
    start(v, "Wi-Fi設定");
    if (in->wfinfo.leaving == 1) {
        say(v, TONE_WAIT, ART_DOTS, "準備中", "正在存好錄音", "接著會重新開機");
        PUT(front, ""); PUT(side, "");
        return;
    }
    if (in->wfinfo.leaving == 2) {
        say(v, TONE_WARN, ART_ALERT, "先等一下", "存滿了 有錄音沒處放", "先連上電腦再設定");
        PUT(front, "再試");
        return;
    }
    say(v, TONE_CALM, ART_WIFI, "用手機設定", in->wfinfo.ssid[0] ? in->wfinfo.ssid : "還沒設定過", "會先重新開機");
    PUT(front, "開始");
}
