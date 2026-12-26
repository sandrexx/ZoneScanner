/* Zone Scanner - visits the memory channels of the chosen zones and stays where somebody talks.
 * Copyright (C) 2026 IZ8UYT Sandro. Licence: GNU General Public License version 3.
 * It never writes the radio's channels. It transmits only with the PTT held and only while it is stopped on a channel.
 * Search: the receiver level of each channel against the noise of its band; then the channel goes on the selected slot and
 * the radio's own squelch (with its tone) decides. Leaving the app puts the slot back as it was, unless OK says stay. */
#include "cec_sdk.h"
#include <string.h>

#ifdef ITA                      /* make EXTRA_CFLAGS=-DITA: the Italian texts */
#define T(it, en) it
#else
#define T(it, en) en
#endif

#define ZONES    10
#define PER_ZONE 99
#define MAXE     (ZONES * PER_ZONE)
#define NSKIP    64
#define NHEARD   20
#define TOP_Y    20
#define FOOT_Y   296
#define SETTLE   12000u        /* us at each of the two looks at a channel */
#define NEAR     2500u         /* 25 kHz: a signal is heard on its neighbours too */
#define NPK      15             /* -35 .. +35 kHz in 5 kHz steps: where is its middle? */
#define UP_DB    10
#define CHECK_MS 900u           /* the squelch has this long to open */
#define WAIT_FA  0xFEu          /* fa: skip until this signal ends */

#define COL_BG    RGB565(6, 11, 28)
#define COL_HEAD  RGB565(18, 58, 120)
#define COL_CARD  RGB565(20, 32, 60)
#define COL_SEL   RGB565(18, 56, 110)
#define COL_OFF   RGB565(34, 48, 78)
#define COL_Y     RGB565(255, 225, 74)
#define COL_TXT   RGB565(255, 255, 255)
#define COL_DIM   RGB565(138, 154, 184)
#define COL_A     RGB565(70, 195, 255)
#define COL_V     RGB565(50, 224, 112)
#define COL_B     RGB565(47, 111, 192)
#define COL_CH    RGB565(10, 20, 48)
#define COL_O     RGB565(255, 160, 40)
#define COL_GR    RGB565(14, 58, 34)
#define COL_TX    RGB565(70, 10, 14)
#define COL_TXR   RGB565(170, 24, 30)

enum { F_S11, F_S14, F_S20, F_M26, F_N };
static const int STD_ID[F_N] = { CEC_FONT_S11, CEC_FONT_S14, CEC_FONT_S20, CEC_FONT_M26 };
static const int OEM_ID[F_N] = { FONT12, FONT16, FONT24, FONT24 };
static cec_font_t s_font[F_N];
static bool s_has_font[F_N];

enum { P_ZONES, P_SCAN, P_FOUND, P_AIR, P_HEARD, P_SKIP, P_MSG };
typedef struct { uint32_t f; uint16_t idx; uint8_t fa, band : 2, sk : 1; } ent_t;   /* sk: never stop here */
typedef struct { uint32_t f, ms; uint16_t idx; uint8_t n, lv; } heard_t;

static ent_t s_e[MAXE];
static int s_ne, s_na, s_cur, s_round;       /* in the list, not skipped ones */
static int s_from, s_npk, s_ipk; static uint32_t s_pf;   /* looking for the middle of a signal */
static uint8_t s_plv[NPK], s_top;
static uint16_t s_used[ZONES];
static uint8_t s_ok[ZONES], s_fm[ZONES];      /* channels it can search / all of them FM broadcast */
static char s_zname[ZONES][13];
static heard_t s_h[NHEARD];
static int s_nh, s_hsel, s_htop, s_ksel, s_ktop;
static struct { uint32_t magic; uint16_t mask, nskip; struct { uint32_t f; uint16_t idx, pad; } skip[NSKIP]; } s;
#define MAGIC 0x31464452u

static int s_page, s_slot, s_msg_back;
static int s_idx = -1;                        /* the channel it is stopped on */
static cec_vfo_cfg_t s_prev, s_v;
static bool s_saved, s_stay, s_held, s_check;
static uint32_t s_t_lv, s_t, s_t_open, s_t_last, s_t_msg, s_t_tx, s_t_ago;
static uint8_t s_hit, s_lv, s_open, s_lvl;
static uint8_t s_ll[MAXE];                    /* the last level of every channel in the list */
static uint8_t s_now, s_max;                  /* stopped: the level now and the loudest */
static uint32_t s_t_list; static int s_rshown;
static int s_pick = -1, s_ptop;                /* the search waits while a heard channel is picked */
static uint8_t s_floor[3], s_m1[3], s_m2[3];  /* noise of low band / VHF / UHF; the two lowest of this round */
static int s_learn[24], s_nlearn, s_ilearn;   /* a short look at the noise before the first round */

/* ---- text and shapes ---- */
static int txt(int f, int y, int x, const char *t, uint16_t fg, uint16_t bg)
{
    if (s_has_font[f]) return font->text(&s_font[f], y, x, t, fg, bg);
    return gfx->text(y, x, t, OEM_ID[f], bg, fg);
}
static int txt_w(int f, const char *t)
{
    if (s_has_font[f]) return font->width(&s_font[f], t);
    return (int)strlen(t) * (OEM_ID[f] == FONT12 ? 6 : OEM_ID[f] == FONT16 ? 8 : 13);
}
static void txt_r(int f, int y, int xr, const char *t, uint16_t fg, uint16_t bg) { txt(f, y, xr - txt_w(f, t), t, fg, bg); }
static void txt_c(int f, int y, int xc, const char *t, uint16_t fg, uint16_t bg) { txt(f, y, xc - txt_w(f, t) / 2, t, fg, bg); }
static void txt_fit(int f, int y, int x, int w, const char *in, uint16_t fg, uint16_t bg)
{
    char t[24]; dk_sprintf(t, sizeof t, "%s", in);
    for (int n = (int)strlen(t); n > 1 && txt_w(f, t) > w; ) t[--n] = 0;
    txt(f, y, x, t, fg, bg);
}
static void box(int y, int x, int w, int h, uint16_t c)           /* round corners: 3 px */
{
    gfx->fill(y, x + 3, w - 6, 1, c); gfx->fill(y + 1, x + 1, w - 2, 2, c);
    gfx->fill(y + 3, x, w, h - 6, c);
    gfx->fill(y + h - 3, x + 1, w - 2, 2, c); gfx->fill(y + h - 1, x + 3, w - 6, 1, c);
}
static void card(int y, int x, int w, int h, uint16_t edge, uint16_t c) { box(y, x, w, h, edge); if (edge != c) box(y + 2, x + 2, w - 4, h - 4, c); }
static void draw_foot(const char *f) { gfx->fill(FOOT_Y + 1, 0, 240, 23, COL_BG); txt_c(F_S14, FOOT_Y + 5, 120, f, COL_DIM, COL_BG); }
static void page(const char *t, const char *r, const char *foot)
{
    gfx->fill(TOP_Y, 0, 240, 30, COL_HEAD); gfx->fill(TOP_Y + 30, 0, 240, FOOT_Y - TOP_Y - 30, COL_BG); gfx->fill(FOOT_Y, 0, 240, 24, COL_BG);
    txt(F_S20, TOP_Y + 4, 10, t, COL_Y, COL_HEAD); if (r) txt_r(F_S14, TOP_Y + 8, 230, r, COL_TXT, COL_HEAD);
    gfx->hline(FOOT_Y, 0, 240, COL_OFF); draw_foot(foot);
}

/* the canvas has 59 rows: the body is drawn once per band */
#define BANDS(y0, y1) for (int yb = (y0); yb < (y1) && (gfx->canvas_open(0, 240, yb, yb + 56 < (y1) ? yb + 56 : (y1), COL_BG), true); gfx->canvas_flush(), yb += 56)

/* ---- formats ---- */
static void fmt_f(char *o, int n, uint32_t f)                      /* 145.6500 */
{
    dk_sprintf(o, n, "%lu.%04lu", (unsigned long)(f / 100000u), (unsigned long)(f % 100000u / 10u));
}
static void fmt_ago(char *o, int n, uint32_t ms)
{
    uint32_t sec = (dk->millis() - ms) / 1000u;
    if (sec < 60u) dk_sprintf(o, n, "%lu s", (unsigned long)sec);
    else if (sec < 6000u) dk_sprintf(o, n, "%lu min", (unsigned long)(sec / 60u));
    else dk_sprintf(o, n, T("%lu ore", "%lu h"), (unsigned long)(sec / 3600u));
}
static void zone_title(int z, char *o, int n) { if (s_zname[z][0] && strncmp(s_zname[z], "Zone ", 5) != 0) dk_sprintf(o, n, "%s", s_zname[z]); else dk_sprintf(o, n, T("Zona %d", "Zone %d"), z + 1); }
static void ch_name(int idx, char *o, int n)
{
    cec_ch_t c;
    if (radio->ch_read(idx, &c) == 0 && c.name[0]) { c.name[12] = 0; dk_sprintf(o, n, "%s", c.name); }
    else dk_sprintf(o, n, T("Canale %d", "Channel %d"), idx % PER_ZONE + 1);
}

/* ---- channels ---- */
static bool broadcast(uint32_t f) { return f >= 8700000u && f < 10800000u; }   /* another receiver, always on the air */
static int band_of(uint32_t f) { return f < 6400000u ? 0 : f < 30000000u ? 1 : 2; }
static int skipped(int idx, uint32_t f) { for (int i = 0; i < s.nskip; i++) if (s.skip[i].idx == idx && s.skip[i].f == f) return i; return -1; }
static void save(void) { if (!dk->data_write(0, &s, sizeof s)) dk_log("save failed"); }
static void read_zones(void)
{
    cec_ch_t c; int tot = 0;
    radio->ch_used(s_used);
    for (int z = 0; z < ZONES; z++) {
        int fm = 0; s_ok[z] = 0; radio->zone_label(z, s_zname[z]); s_zname[z][12] = 0;
        if (s_used[z]) for (int i = 0; i < PER_ZONE; i++) {
            if (radio->ch_read(z * PER_ZONE + i, &c) != 0) continue;
            if (broadcast(c.rx_f10)) fm++; else if (radio->rx_allowed(c.rx_f10)) s_ok[z]++;
        }
        s_fm[z] = !s_ok[z] && fm; tot += s_ok[z];
        if (!s_ok[z]) s.mask &= (uint16_t)~(1u << z);
    }
    dk_log("zones read, %d channels to search, mask %03x", tot, s.mask);
}
static void build(void)
{
    cec_ch_t c; s_ne = s_na = 0;
    for (int z = 0; z < ZONES; z++) if (s.mask >> z & 1) for (int i = 0; i < PER_ZONE; i++) {
        int idx = z * PER_ZONE + i;
        if (radio->ch_read(idx, &c) != 0 || broadcast(c.rx_f10) || !radio->rx_allowed(c.rx_f10)) continue;
        uint8_t sk = skipped(idx, c.rx_f10) >= 0; if (!sk) s_na++;
        s_e[s_ne++] = (ent_t){ .f = c.rx_f10, .idx = (uint16_t)idx, .fa = 0, .band = band_of(c.rx_f10) & 3, .sk = sk & 1 };
    }
}

/* ---- the slot ---- */
static int put_channel(int zone, int ch)                            /* zone and channel as vfo_get gives them */
{
    cec_vfo_cfg_t v; int rc = 0;
    if (radio->vfo_get(s_slot, &v) != 0) return -1;
    if (v.ch_mode != 1) { v.ch_mode = 1; rc = radio->vfo_set(s_slot, &v, CEC_VF_VFOMODE); if (rc) return rc; radio->vfo_get(s_slot, &v); }
    if (v.zone != zone) { v.zone = (uint8_t)zone; radio->vfo_set(s_slot, &v, CEC_VF_ZONE); radio->vfo_get(s_slot, &v); }
    v.ch = (uint16_t)ch;
    return radio->vfo_set(s_slot, &v, CEC_VF_CH);
}
static bool set_channel(int idx, uint32_t f)
{
    if (!s_saved) { s_saved = radio->vfo_get(s_slot, &s_prev) == 0; dk_log("was mode=%d zone=%d ch=%d f=%lu", s_prev.ch_mode, s_prev.zone, s_prev.ch, (unsigned long)s_prev.rx_f10); }
    int rc = put_channel(idx / PER_ZONE, idx % PER_ZONE);
    radio->vfo_get(s_slot, &s_v);
    if (rc != 0 || s_v.rx_f10 != f) { rc = put_channel(0, idx); radio->vfo_get(s_slot, &s_v); }   /* zones off: absolute numbers */
    bool ok = rc == 0 && s_v.ch_mode == 1 && s_v.rx_f10 == f;
    if (!ok) dk_log("channel %d rc=%d f=%lu MISMATCH", idx, rc, (unsigned long)s_v.rx_f10);
    return ok;
}
static void put_back(void)
{
    if (!s_saved || s_stay) return;
    s_saved = false;
    int rc = put_channel(s_prev.zone, s_prev.ch);
    cec_vfo_cfg_t v; radio->vfo_get(s_slot, &v);
    if (s_prev.ch_mode != 1) { v.ch_mode = s_prev.ch_mode; rc = radio->vfo_set(s_slot, &v, CEC_VF_VFOMODE); }
    radio->vfo_get(s_slot, &v);
    dk_log("back mode=%d zone=%d ch=%d f=%lu rc=%d", v.ch_mode, v.zone, v.ch, (unsigned long)v.rx_f10, rc);
}

/* ---- receiver ---- */
static void rx_on(uint32_t f)                                       /* the sweep measures with the speaker off; rx_tune would hiss at every channel */
{
    cec_sweep_t q = { .start_f10 = f, .step_f10 = 1u, .count = 2, .settle_us = SETTLE };
    int rc = sweep->start(&q); s_held = true; s_t = dk->millis();
    if (rc) dk_log("sweep %d f=%lu", rc, (unsigned long)f);
}
static bool rx_level(uint32_t now, uint8_t *lv)                     /* true: measured (0 = could not) */
{
    static uint8_t b[4]; int done, rc = sweep->poll(b, &done);
    if (rc == 0 && now - s_t < 300u) return false;
    *lv = rc != 1 ? 0 : b[0] > b[1] ? b[0] : b[1];
    return true;
}
static void rx_free(void) { if (s_held) { sweep->stop(); radio->rx_off(); s_held = false; } }

/* ---- levels: dBm + 160, S as the main screen of the radio shows it ---- */
static int s_unit(uint8_t lv) { int s = ((int)lv - 43) / 3; return s < 0 ? 0 : s > 9 ? 9 : s; }
static int s_plus(uint8_t lv) { int q = lv < 80 ? 0 : (lv - 80) / 5 * 10; return q > 60 ? 60 : q; }
static void fmt_s(char *o, int n, uint8_t lv) { int q = s_plus(lv); if (q) dk_sprintf(o, n, "S9+%d", q); else dk_sprintf(o, n, "S%d", s_unit(lv)); }
static uint16_t s_col(uint8_t lv) { int s = s_unit(lv); return s_plus(lv) || s == 9 ? COL_O : s >= 3 ? COL_V : COL_B; }

/* ---- pages ---- */
static void draw_tile(int z)
{
    int y = 53 + z / 2 * 44, x = 6 + z % 2 * 115; bool on = s.mask >> z & 1, ok = s_ok[z];
    uint16_t c = on ? COL_GR : COL_CARD; char b[20];
    card(y, x, 113, 41, on ? COL_V : c, c);
    dk_sprintf(b, sizeof b, "%d", (z + 1) % 10); txt(F_S14, y + 5, x + 8, b, ok ? COL_Y : COL_DIM, c);
    zone_title(z, b, sizeof b); txt_fit(F_S14, y + 5, x + 22, 86, b, ok ? COL_TXT : COL_DIM, c);
    if (ok) dk_sprintf(b, sizeof b, T("%d canali", "%d channels"), s_ok[z]); else dk_sprintf(b, sizeof b, "%s", s_fm[z] ? T("radio FM: no", "FM radio: no") : s_used[z] ? T("fuori banda", "out of band") : T("vuota", "empty"));
    txt(F_S11, y + 23, x + 22, b, COL_DIM, c);
    if (on) for (int i = 0; i < 10; i++) gfx->fill(i < 4 ? y + 26 + i : y + 33 - i, x + 94 + i, 2, 3, COL_V);
}
static void draw_total(void)
{
    char b[40]; int n = 0, c = 0;
    for (int z = 0; z < ZONES; z++) if (s.mask >> z & 1) { n++; c += s_ok[z]; }
    gfx->fill(274, 0, 240, 20, COL_BG);
    if (n) dk_sprintf(b, sizeof b, T("%d %s, %d canali", "%d %s, %d channels"), n, n == 1 ? T("zona", "zone") : T("zone", "zones"), c); else dk_sprintf(b, sizeof b, T("segna almeno una zona", "mark at least one zone"));
    txt_c(F_S14, 275, 120, b, n ? COL_Y : COL_O, COL_BG);
}
static void show_zones(void)
{
    s_page = P_ZONES; page("Zone Scanner", NULL, T("1-0 segna  * tutte  # sentiti  OK", "1-0 mark  * all  # heard  OK"));
    for (int z = 0; z < ZONES; z++) draw_tile(z);
    draw_total();
}
static void draw_card(void)                                         /* the channel under the receiver and the levels of its zone */
{
    const ent_t *e = &s_e[s_cur]; char b[32], n[16]; int z = e->idx / PER_ZONE, first = 0, tot = 0; uint8_t lv = s_ll[s_cur];
    int rs = s_pick >= 0 ? -2 : s_nlearn ? 0 : s_round + 1;
    if (rs != s_rshown) {
        s_rshown = rs; gfx->fill(TOP_Y, 120, 120, 30, COL_HEAD);
        if (rs == -2) dk_sprintf(b, sizeof b, T("in pausa", "paused")); else if (rs) dk_sprintf(b, sizeof b, T("giro %d", "round %d"), rs); else dk_sprintf(b, sizeof b, T("ascolto il rumore", "learning the noise"));
        txt_r(F_S14, TOP_Y + 8, 230, b, rs == -2 ? COL_O : COL_TXT, COL_HEAD);
    }
    for (int i = 0; i < s_ne; i++) if (s_e[i].idx / PER_ZONE == z) { if (!tot) first = i; tot++; }
    BANDS(54, 166) {
    card(54, 8, 224, 46, s_check ? COL_O : COL_A, COL_CARD);
    ch_name(e->idx, n, sizeof n); txt_fit(F_S20, 58, 17, 120, n, COL_TXT, COL_CARD);
    fmt_f(b, sizeof b, e->f); txt_r(F_S20, 58, 223, b, COL_Y, COL_CARD);
    zone_title(z, n, sizeof n); dk_sprintf(b, sizeof b, "%d  %s  %d/%d", (z + 1) % 10, n, s_cur - first + 1, tot); txt_fit(F_S14, 80, 17, 126, b, COL_DIM, COL_CARD);
    if (lv) { fmt_s(n, sizeof n, lv); dk_sprintf(b, sizeof b, "%s  %d dBm", n, lv - 160); txt_r(F_S14, 80, 223, b, COL_A, COL_CARD); }
    box(103, 8, 224, 63, COL_CH);
    for (int s = 3; s <= 9; s += 3) gfx->fill(162 - s * 5, 11, 218, 1, COL_CARD);
    txt(F_S11, 105, 12, "S9", COL_DIM, COL_CH);
    int w = 218 / tot - 1; if (w < 1) w = 1; if (w > 10) w = 10;
    for (int i = 0; i < tot; i++) {
        uint8_t v = s_ll[first + i]; int x = 11 + i * 218 / tot, h = v < 40 ? 2 : (v - 40) * 5 / 3 + 2; if (h > 56) h = 56;
        if (first + i == s_cur) gfx->fill(105, x + w / 2, 1, 58, COL_TXT);
        if (v) gfx->fill(163 - h, x, w, h, s_col(v));
    }
    }
}
static void draw_heard(void)
{
    char b[24], n[16]; s_t_list = dk->millis();
    if (s_pick < 0) s_ptop = 0;
    else if (s_pick < s_ptop) s_ptop = s_pick;
    else if (s_pick > s_ptop + 4) s_ptop = s_pick - 4;
    for (int k = 0; k < 5 && s_ptop + k < s_nh; k++) {
        const heard_t *h = &s_h[s_ptop + k]; int y = 184 + k * 22; bool on = s_ptop + k == s_pick; uint16_t c = on ? COL_SEL : COL_CARD;
        gfx->canvas_open(8, 232, y, y + 21, COL_BG);
        card(y, 8, 224, 21, on ? COL_A : c, c);
        ch_name(h->idx, n, sizeof n); txt_fit(F_S14, y + 3, 14, 94, n, on ? COL_TXT : COL_Y, c);
        fmt_f(b, sizeof b, h->f); txt_r(F_S14, y + 3, 164, b, COL_TXT, c);
        dk_sprintf(b, sizeof b, "S%d%s", s_unit(h->lv), s_plus(h->lv) ? "+" : ""); txt_c(F_S14, y + 3, 180, b, COL_V, c);
        fmt_ago(b, sizeof b, h->ms); txt_r(F_S11, y + 5, 227, b, COL_DIM, c);
        gfx->canvas_flush();
    }
}
static void show_scan(void)
{
    char b[8];
    s_page = P_SCAN; s_rshown = -1; s_pick = -1; page("Zone Scanner", NULL, T("OK ferma   # salta zona   EXIT", "OK stop   # next zone   EXIT"));
    txt(F_S14, 167, 12, T("SENTITI PRIMA", "HEARD BEFORE"), COL_O, COL_BG);
    if (s_nh) { dk_sprintf(b, sizeof b, "%d", s_nh); txt_r(F_S14, 167, 228, b, COL_DIM, COL_BG);
        for (int i = 0; i < 6; i++) { gfx->fill(172 + i, 188 - i, 2 * i + 1, 1, COL_A); gfx->fill(177 - i, 202 - i, 2 * i + 1, 1, COL_A); } } else txt(F_S14, 190, 12, T("ancora nessuno", "nobody yet"), COL_DIM, COL_BG);
    draw_heard(); draw_card();
}
static int heard_n(void) { for (int i = 0; i < s_nh; i++) if (s_h[i].idx == s_idx) return s_h[i].n; return 0; }
static void found_live(void)                                        /* what moves on the found page */
{
    static const struct { uint8_t at; const char *t; } M[7] = { { 0, "S1" }, { 3, "3" }, { 5, "5" }, { 7, "7" }, { 9, "9" }, { 14, "+20" }, { 19, "+40" } };
    char b[32], t[12]; bool op = s_open == 1; uint16_t c = op ? COL_GR : COL_CARD, e = op ? COL_V : COL_A;
    int q = s_plus(s_now), bars = q ? 10 + q / 4 : s_unit(s_now) * 10 / 9; if (bars > 22) bars = 22;
    BANDS(54, 222) {
    card(54, 8, 224, 97, e, c);
    txt(F_S14, 59, 18, op ? T("PARLANO QUI", "TALKING HERE") : T("FERMO QUI", "STOPPED HERE"), e, c);
    if (op) { uint32_t s = (dk->millis() - s_t_open) / 1000u; dk_sprintf(b, sizeof b, T("da %lu:%02lu", "for %lu:%02lu"), (unsigned long)(s / 60u), (unsigned long)(s % 60u)); }
    else if (s_t_last) { fmt_ago(t, sizeof t, s_t_last); dk_sprintf(b, sizeof b, T("%s fa", "%s ago"), t); }
    else b[0] = 0;
    txt_r(F_S14, 59, 222, b, op ? COL_TXT : COL_DIM, c);
    ch_name(s_idx, b, sizeof b); txt_c(F_M26, 77, 120, b, COL_TXT, c);
    fmt_f(b, sizeof b, s_v.rx_f10); txt_c(F_M26, 104, 120, b, COL_Y, c);
    zone_title(s_idx / PER_ZONE, t, sizeof t); dk_sprintf(b, sizeof b, "%d  %s", (s_idx / PER_ZONE + 1) % 10, t); txt_fit(F_S14, 132, 18, 120, b, COL_TXT, c);
    dk_sprintf(b, sizeof b, T("canale %d", "channel %d"), s_idx % PER_ZONE + 1); txt_r(F_S14, 132, 222, b, COL_TXT, c);
    fmt_s(b, sizeof b, s_now); txt(F_M26, 157, 14, b, op ? COL_V : COL_DIM, COL_BG);
    dk_sprintf(b, sizeof b, "%d dBm", s_now - 160); txt_r(F_S14, 154, 226, b, COL_TXT, COL_BG);
    if (s_max) { fmt_s(t, sizeof t, s_max); dk_sprintf(b, sizeof b, "max %s  %d dBm", t, s_max - 160); txt_r(F_S14, 170, 226, b, COL_O, COL_BG); }
    for (int k = 0; k < 22; k++) gfx->fill(189, 14 + k * 97 / 10, 8, 17, k < bars ? k < 10 ? COL_V : k < 14 ? COL_Y : COL_O : COL_OFF);
    for (int k = 0; k < 7; k++) txt_c(F_S11, 208, 18 + M[k].at * 97 / 10, M[k].t, bars > M[k].at ? COL_TXT : COL_DIM, COL_BG);
    }
}
static void draw_boxes(void)
{
    static const char *const K[4] = { T("TONO", "TONE"), "SHIFT", T("POTENZA", "POWER"), T("SENTITO", "HEARD") }; char b[4][12]; int n = heard_n();
    if (s_v.tx_tone_type == 1) dk_sprintf(b[0], 12, "%lu.%lu", (unsigned long)(s_v.tx_tone / 10u), (unsigned long)(s_v.tx_tone % 10u)); else dk_sprintf(b[0], 12, "%s", s_v.tx_tone_type ? "DCS" : "no");
    if (s_v.tx_f10 == s_v.rx_f10) dk_sprintf(b[1], 12, "no");
    else { bool up = s_v.tx_f10 > s_v.rx_f10; uint32_t d = (up ? s_v.tx_f10 - s_v.rx_f10 : s_v.rx_f10 - s_v.tx_f10) / 100u; dk_sprintf(b[1], 12, "%c%lu.%03lu", up ? '+' : '-', (unsigned long)(d / 1000u), (unsigned long)(d % 1000u)); }
    dk_sprintf(b[2], 12, "%s", s_v.power == 0 ? T("ALTA", "HIGH") : s_v.power == 1 ? T("MEDIA", "MID") : T("BASSA", "LOW"));
    dk_sprintf(b[3], 12, n == 1 ? T("%d volta", "%d time") : T("%d volte", "%d times"), n);
    for (int i = 0; i < 4; i++) { int x = 8 + i * 57; box(224, x, 53, 37, COL_CARD); txt_c(F_S11, 227, x + 26, K[i], COL_DIM, COL_CARD); txt_c(F_S14, 242, x + 26, b[i], COL_TXT, COL_CARD); }
}
static void show_found(void)
{
    s_page = P_FOUND; page("Zone Scanner", NULL, T("PTT parla   # riparti   EXIT", "PTT talk   # go on   EXIT"));
    draw_boxes();
    txt_c(F_S14, 263, 120, T("* salta sempre questo canale", "* always skip this channel"), COL_O, COL_BG);
    txt_c(F_S14, 279, 120, T("OK resta qui ed esci", "OK stay here and leave"), COL_A, COL_BG);
    found_live();
}
static void show_air(void)
{
    char b[24], n[16]; s_page = P_AIR;
    gfx->fill(TOP_Y, 0, 240, 300, COL_TX);
    ch_name(s_idx, n, sizeof n); txt_c(F_M26, 60, 120, n, COL_TXT, COL_TX);
    box(104, 16, 208, 42, COL_TXR); txt_c(F_S20, 114, 120, T("IN TRASMISSIONE", "ON AIR"), COL_TXT, COL_TXR);
    fmt_f(b, sizeof b, s_v.tx_f10); txt_c(F_M26, 168, 120, b, COL_Y, COL_TX);
    if (s_v.tx_tone_type == 1) { dk_sprintf(b, sizeof b, T("tono %lu.%lu", "tone %lu.%lu"), (unsigned long)(s_v.tx_tone / 10u), (unsigned long)(s_v.tx_tone % 10u)); txt_c(F_S20, 208, 120, b, COL_TXT, COL_TX); }
    txt_c(F_S14, 262, 120, T("lascia il PTT per ascoltare", "release PTT to listen"), COL_TXT, COL_TX);
}
static void show_msg(const char *a, const char *b)
{
    s_msg_back = s_page; s_page = P_MSG; page("Zone Scanner", NULL, T("EXIT indietro", "EXIT back"));
    txt_c(F_S20, 130, 120, a, COL_O, COL_BG); txt_c(F_S14, 164, 120, b, COL_TXT, COL_BG); s_t_msg = dk->millis();
}
static void list_row(int k, bool sel, const char *n, uint16_t nc, uint32_t f, const char *l, const char *r)
{
    int y = 54 + k * 48; uint16_t c = sel ? COL_SEL : COL_CARD; char b[16];
    card(y, 8, 224, 45, sel ? COL_A : c, c);
    txt_fit(F_S20, y + 4, 18, 116, n, nc, c); fmt_f(b, sizeof b, f); txt_r(F_S14, y + 7, 222, b, COL_TXT, c);
    txt(F_S11, y + 28, 18, l, COL_DIM, c); txt_r(F_S11, y + 28, 222, r, COL_V, c);
}
static void show_heard(void)
{
    char n[16], l[40], r[16], z[14], a[12];
    dk_sprintf(l, sizeof l, "%d", s_nh); s_page = P_HEARD; page(T("Sentiti", "Heard"), l, T("OK vai li  * cancella  # saltati", "OK go  * clear  # skipped"));
    if (!s_nh) txt_c(F_S14, 150, 120, T("Ancora nessuno", "Nobody yet"), COL_DIM, COL_BG);
    if (s_hsel < s_htop) s_htop = s_hsel;
    if (s_hsel > s_htop + 4) s_htop = s_hsel - 4;
    for (int k = 0; k < 5 && s_htop + k < s_nh; k++) {
        const heard_t *h = &s_h[s_htop + k];
        ch_name(h->idx, n, sizeof n); zone_title(h->idx / PER_ZONE, z, sizeof z); fmt_ago(a, sizeof a, h->ms);
        fmt_s(r, sizeof r, h->lv); dk_sprintf(l, sizeof l, T("%s fa  %s  %s", "%s ago  %s  %s"), a, r, z); dk_sprintf(r, sizeof r, h->n == 1 ? T("%d volta", "%d time") : T("%d volte", "%d times"), h->n);
        list_row(k, s_htop + k == s_hsel, n, COL_Y, h->f, l, r);
    }
}
static void show_skip(void)
{
    char n[16], l[16], z[14];
    dk_sprintf(l, sizeof l, "%d", s.nskip); s_page = P_SKIP; page(T("Canali saltati", "Skipped channels"), l, T("OK rimetti   * tutti   EXIT", "OK put back   * all   EXIT"));
    if (!s.nskip) { txt_c(F_S14, 140, 120, T("Nessun canale saltato", "No skipped channels"), COL_DIM, COL_BG); return; }
    if (s_ksel < s_ktop) s_ktop = s_ksel;
    if (s_ksel > s_ktop + 4) s_ktop = s_ksel - 4;
    for (int k = 0; k < 5 && s_ktop + k < s.nskip; k++) {
        int i = s_ktop + k; ch_name(s.skip[i].idx, n, sizeof n); zone_title(s.skip[i].idx / PER_ZONE, z, sizeof z);
        list_row(k, i == s_ksel, n, COL_O, s.skip[i].f, z, "");
    }
}

/* ---- the search ---- */
static void wait_end(uint32_t f);
static void check_end(void);
static uint8_t cap(int b) { return b == 0 ? 75 : 55; }              /* dBm + 160: the noise is never believed to be louder than this */
static void set_floor(int b) { uint8_t v = s_m2[b] != 0xFF ? s_m2[b] : s_m1[b]; if (v != 0xFF) s_floor[b] = v < cap(b) ? v : cap(b); s_m1[b] = s_m2[b] = 0xFF; }
static void level(int b, uint8_t lv) { if (!lv) return; if (lv < s_m1[b]) { s_m2[b] = s_m1[b]; s_m1[b] = lv; } else if (lv < s_m2[b]) s_m2[b] = lv; }
static void go(int i) { s_cur = i; s_hit = 0; s_npk = 0; s_check = false; rx_on(s_e[i].f); }
static void next(void)
{
    int n = s_cur;
    do n++; while (n < s_ne && s_e[n].sk);
    if (n >= s_ne) { n = 0; s_round++; for (int b = 0; b < 3; b++) set_floor(b); if (s_round <= 3) dk_log("round %d noise %d %d %d", s_round, s_floor[0], s_floor[1], s_floor[2]); while (n < s_ne - 1 && s_e[n].sk) n++; }
    go(n);
}
static void scan_start(void)
{
    build();
    if (!s_na) { s_ne = 0; show_msg(T("Niente da cercare", "Nothing to search"), s.mask ? T("i canali sono tutti saltati", "all channels are skipped") : T("segna almeno una zona", "mark at least one zone")); return; }
    s_round = 0; s_cur = 0; s_nlearn = s_ilearn = 0; memset(s_ll, 0, sizeof s_ll);
    for (int b = 0; b < 3; b++) {
        int n = 0, k = 0; for (int i = 0; i < s_ne; i++) n += s_e[i].band == b;
        s_floor[b] = cap(b); s_m1[b] = s_m2[b] = 0xFF;
        int step = n > 8 ? n / 8 : 1, got = 0;
        for (int i = 0; i < s_ne && got < 8; i++) if (s_e[i].band == b && k++ % step == 0) { s_learn[s_nlearn++] = i; got++; }
    }
    dk_log("search %d channels", s_na);
    show_scan(); go(s_learn[0]);
}
static void wait_end(uint32_t f)                                    /* this signal is known: not again until it ends */
{
    for (int i = 0; i < s_ne; i++) { uint32_t d = s_e[i].f > f ? s_e[i].f - f : f - s_e[i].f; if (d <= NEAR) s_e[i].fa = WAIT_FA; }
}
static void resume(void)                                            /* on from the channel it is stopped on */
{
    if (!s_ne) { scan_start(); return; }
    if (s_open == 1) wait_end(s_v.rx_f10);
    s_idx = -1; s_nlearn = 0; next(); show_scan();
}
static void heard_add(int idx, uint32_t f, uint8_t lv)
{
    heard_t h = { .f = f, .idx = (uint16_t)idx, .lv = lv }; int i = 0;
    while (i < s_nh && s_h[i].idx != idx) i++;
    if (i < s_nh) h.n = s_h[i].n; else { if (s_nh < NHEARD) s_nh++; i = s_nh - 1; }
    memmove(&s_h[1], &s_h[0], (size_t)i * sizeof h);
    if (h.n < 255) h.n++;
    h.ms = dk->millis(); s_h[0] = h;
}
static void check_start(uint8_t lv)
{
    s_lv = lv; rx_free();
    for (;;) {
        const ent_t *e = &s_e[s_cur]; int i = s_cur + 1;
        if (set_channel(e->idx, e->f)) { s_check = true; s_t = dk->millis(); draw_card(); return; }
        while (i < s_ne && (s_e[i].f != e->f || s_e[i].sk)) i++;
        if (i >= s_ne) break;
        s_cur = i;
    }
    check_end();
}
static void check_fail(void)                                        /* closed: the same frequency may be there again with another tone */
{
    uint32_t f = s_e[s_cur].f;
    for (int i = s_cur + 1; i < s_ne; i++) if (s_e[i].f == f && !s_e[i].sk) { s_cur = i; check_start(s_lv); return; }
    check_end();
}
static void check_end(void)                                         /* nobody for us: on from where the search was, never back */
{
    uint32_t f = s_e[s_cur].f;
    for (int i = 0; i < s_ne; i++) { uint32_t d = s_e[i].f > f ? s_e[i].f - f : f - s_e[i].f; if (d <= NEAR && s_e[i].fa != WAIT_FA) s_e[i].fa = s_lv; }
    s_e[s_from].fa = s_lv; s_cur = s_from; next(); draw_card();
}
static void peak_start(void) { s_from = s_cur; s_pf = s_e[s_cur].f - 3500u; s_npk = NPK; s_ipk = 0; rx_on(s_pf); }
static bool peak_tick(uint8_t lv)                                   /* true: s_cur is the channel of the signal */
{
    s_plv[s_ipk++] = lv;
    if (s_ipk < NPK) { rx_on(s_pf + (uint32_t)s_ipk * 500u); return false; }
    int top = 0, sum = 0, n = 0, best = -1; uint32_t bd = 0xFFFFFFFFu;
    for (int i = 0; i < NPK; i++) if (s_plv[i] > top) top = s_plv[i];
    for (int i = 0; i < NPK; i++) if (s_plv[i] + 6 >= top) { sum += i; n++; }
    uint32_t mid = s_pf + (uint32_t)(sum * 500 / n);
    s_npk = 0; s_top = (uint8_t)top;
    for (int i = 0; i < s_ne; i++) {
        uint32_t d = s_e[i].f > mid ? s_e[i].f - mid : mid - s_e[i].f;
        if (d < bd || (d == bd && s_e[best].sk && !s_e[i].sk)) { bd = d; best = i; }
    }
    if (bd > 1000u || s_e[best].sk) { dk_log("signal at %lu: not ours", (unsigned long)mid); wait_end(mid); s_e[s_cur].fa = WAIT_FA; next(); return false; }
    s_cur = best; return true;
}
static void scan_tick(uint32_t now)
{
    ent_t *e = &s_e[s_cur];
    if (s_check) {                                                  /* the radio's squelch has the word */
        cec_radio_info_t ri; radio->radio_info(&ri);
        if (now - s_t < 60u) return;
        if (ri.sq_open && ri.rx_vfo == s_slot) {
            dk_log("found %d f=%lu lev %d noise %d after %lu ms", e->idx, (unsigned long)e->f, s_lv, s_floor[e->band], (unsigned long)(now - s_t));
            s_check = false; s_idx = e->idx; s_open = 1; s_lvl = 0; s_now = s_max = s_lv; s_t_open = s_t_last = now; heard_add(e->idx, e->f, s_lv); show_found();
        } else if (now - s_t > CHECK_MS) { dk_log("no squelch %d lev %d", e->idx, s_lv); check_fail(); }
        return;
    }
    if (s_nh && now - s_t_list > 5000u) draw_heard();
    if (s_pick >= 0) return;
    uint8_t lv; int b = e->band;
    if (!rx_level(now, &lv)) return;
    if (s_npk) { if (peak_tick(lv)) check_start(s_top); return; }
    if (s_nlearn) {
        level(b, lv);
        if (++s_ilearn < s_nlearn) { go(s_learn[s_ilearn]); return; }
        for (int i = 0; i < 3; i++) set_floor(i);
        dk_log("noise %d %d %d", s_floor[0], s_floor[1], s_floor[2]);
        s_nlearn = 0; s_cur = -1; next(); draw_card(); return;
    }
    if (!s_hit) level(b, lv);
    s_ll[s_cur] = lv;
    bool up = lv >= s_floor[b] + UP_DB;
    if (!up) e->fa = 0;
    else if (e->fa == WAIT_FA) up = false;
    else if (e->fa) { if (lv < e->fa) e->fa = lv; up = lv >= e->fa + UP_DB; }
    if (up) { if (++s_hit >= 3) peak_start(); else rx_on(e->f); return; }
    next();
    if (s_cur % 3 == 0) draw_card();
}

static void pick_end(void) { s_pick = -1; draw_foot(T("OK ferma   # salta zona   EXIT", "OK stop   # next zone   EXIT")); go(s_cur); draw_heard(); draw_card(); }
static void pick(int d)
{
    if (!s_nh || s_nlearn) return;
    if (s_pick < 0) { s_pick = d > 0 ? 0 : s_nh - 1; go(s_cur); draw_foot(T("OK vai li   # riparti   EXIT", "OK go there   # go on   EXIT")); draw_card(); }   /* go: the receiver stays held and silent */
    else s_pick = (s_pick + d + s_nh) % s_nh;
    draw_heard();
}

/* ---- stopped on a channel ---- */
static void go_to(int idx, uint32_t f, uint32_t ms)
{
    if (!set_channel(idx, f)) { show_msg(T("Canale cambiato", "Channel changed"), T("non e' piu come prima", "it is not the same any more")); return; }
    s_idx = idx; s_open = 0; s_lvl = 0; s_now = s_max = 0; s_t_last = ms; show_found();
}
static void skip_this(void)
{
    if (s.nskip >= NSKIP) { show_msg(T("Lista piena", "List full"), T("rimetti qualche canale", "put some channels back")); return; }
    if (skipped(s_idx, s_v.rx_f10) < 0) { s.skip[s.nskip].f = s_v.rx_f10; s.skip[s.nskip].idx = (uint16_t)s_idx; s.skip[s.nskip].pad = 0; s.nskip++; save(); dk_log("skip %d", s_idx); }
    for (int i = 0; i < s_ne; i++) if (s_e[i].idx == s_idx && !s_e[i].sk) { s_e[i].sk = 1; s_na--; }
    if (s_ne && !s_na) { s_ne = 0; show_zones(); } else resume();
}
static void ptt_down(void)
{
    if (s_page != P_FOUND) return;
    uint32_t f = s_v.tx_f10;
    if (f >= 10800000u && f < 13700000u) { show_msg(T("Banda aerea", "Air band"), T("qui si ascolta soltanto", "receive only here")); return; }
    if (!keys->down(K_PTT)) return;
    if (!tx->voice(true)) { cec_txinfo_t i; radio->tx_info(&i); dk_log("tx refused %d", i.refused); show_msg(T("Non trasmette qui", "No TX here"), T("frequenza bloccata dalla radio", "refused by the radio")); return; }
    dk_log("tx on %d", s_idx); s_t_tx = dk->millis(); show_air();
}
static void ptt_up(void) { if (s_page != P_AIR) return; tx->voice(false); dk_log("tx off"); s_open = 0; s_t_last = dk->millis(); show_found(); }
static void found_tick(uint32_t now)
{
    cec_radio_info_t ri; radio->radio_info(&ri);
    uint8_t op = ri.sq_open && ri.rx_vfo == s_slot, lv = (uint8_t)(ri.rssi_raw / 2);
    if (now - s_t_lv > 60u) { s_t_lv = now; s_now = lv > s_now ? lv : (uint8_t)((s_now * 3 + lv) / 4); }   /* up at once, down slowly */
    if (op && s_open != 1) { s_t_open = now; s_max = 0; heard_add(s_idx, s_v.rx_f10, lv); draw_boxes(); }
    if (op) { s_t_last = now; if (lv > s_max) s_max = lv; if (s_nh && s_h[0].idx == s_idx) { s_h[0].ms = now; if (lv > s_h[0].lv) s_h[0].lv = lv; } }
    if (op != s_open || (s_now != s_lvl && now - s_t_ago > 150u) || now - s_t_ago >= 1000u) { s_open = op; s_lvl = s_now; s_t_ago = now; found_live(); }
}
static void to_main(void)
{
    s_stay = true; int rc = dk->screen_open(CEC_SCR_MAIN, 0);
    dk_log("stay on %d rc=%d", s_idx, rc); if (rc != 0) dk->quit();
}

/* ---- keys ---- */
static void on_key(uint8_t type, uint8_t key)
{
    if (key == K_PTT) { if (type == EV_PRESS) ptt_down(); else if (type == EV_RELEASE) ptt_up(); return; }
    if (type != EV_PRESS && type != EV_REPEAT) return;
    int d = key == K_DOWN ? 1 : key == K_UP ? -1 : 0;
    if (d && s_page == P_SCAN) { pick(d); return; }
    if (d && s_page == P_HEARD && s_nh) { s_hsel = (s_hsel + d + s_nh) % s_nh; show_heard(); return; }
    if (d && s_page == P_SKIP && s.nskip) { s_ksel = (s_ksel + d + s.nskip) % s.nskip; show_skip(); return; }
    if (type != EV_PRESS || s_page == P_AIR) return;
    bool back = key == K_EXIT || key == K_SIDE_B;
    switch (s_page) {
    case P_ZONES: {
        int n = keys->digit(key);
        if (back) { put_back(); dk->quit(); return; }
        if (n >= 0) { int z = (n + 9) % 10; if (s_ok[z]) { s.mask ^= (uint16_t)(1u << z); draw_tile(z); draw_total(); } }
        else if (key == K_STAR) {
            uint16_t all = 0; for (int z = 0; z < ZONES; z++) if (s_ok[z]) all |= (uint16_t)(1u << z);
            s.mask = s.mask == all ? 0 : all; for (int z = 0; z < ZONES; z++) draw_tile(z); draw_total();
        } else if (key == K_HASH) { s_hsel = s_htop = 0; show_heard(); }
        else if (key == K_MENU) { save(); scan_start(); }
        return; }
    case P_SCAN:
        if (s_pick >= 0) {
            if (back || key == K_HASH) pick_end();
            else if (key == K_MENU) { heard_t h = s_h[s_pick]; s_pick = -1; rx_free(); go_to(h.idx, h.f, h.ms); }
            return;
        }
        if (back || key == K_MENU) { rx_free(); s_check = false; show_zones(); }
        else if (key == K_HASH && !s_nlearn && !s_check && !s_npk) {
            int z = s_e[s_cur].idx / PER_ZONE, i = s_cur;
            while (i < s_ne && s_e[i].idx / PER_ZONE == z) i++;
            s_cur = i - 1; next(); draw_card();
        }
        return;
    case P_FOUND:
        if (back) show_zones();
        else if (key == K_HASH) resume();
        else if (key == K_STAR) skip_this();
        else if (key == K_MENU) to_main();
        return;
    case P_HEARD:
        if (back) show_zones();
        else if (key == K_HASH) { s_ksel = s_ktop = 0; show_skip(); }
        else if (key == K_STAR) { s_nh = 0; s_hsel = s_htop = 0; show_heard(); }
        else if (key == K_MENU && s_nh) go_to(s_h[s_hsel].idx, s_h[s_hsel].f, s_h[s_hsel].ms);
        return;
    case P_SKIP:
        if (back) show_zones();
        else if (key == K_STAR && s.nskip) { s.nskip = 0; s_ne = 0; save(); show_skip(); }
        else if (key == K_MENU && s.nskip) {
            memmove(&s.skip[s_ksel], &s.skip[s_ksel + 1], (size_t)(s.nskip - s_ksel - 1) * sizeof s.skip[0]); s.nskip--; s_ne = 0;
            if (s_ksel >= s.nskip) s_ksel = s.nskip ? s.nskip - 1 : 0;
            save(); show_skip();
        }
        return;
    case P_MSG: if (s_msg_back == P_FOUND) show_found(); else show_zones(); return;
    }
}
static void on_event(uint32_t ev, uint32_t arg)
{
    (void)arg;
    if (ev != CEC_AE_RESUME) return;
    if (s_page == P_AIR) tx->voice(false);
    rx_free(); s_check = false; show_zones();
}
static void on_tick(void)
{
    uint32_t now = dk->millis();
    if (s_page == P_AIR) {                                          /* never on the air without the key */
        cec_txinfo_t i; radio->tx_info(&i);
        if (!keys->down(K_PTT) || (now - s_t_tx > 500u && !i.keyed)) ptt_up();
    } else if (s_page == P_SCAN) scan_tick(now);
    else if (s_page == P_FOUND) found_tick(now);
    else if (s_page == P_MSG && now - s_t_msg > 2500u) { if (s_msg_back == P_FOUND) show_found(); else show_zones(); }
}
static void on_exit(void) { if (s_page == P_AIR) tx->voice(false); rx_free(); put_back(); }
static const cec_app_cb_t CB = { .tick = on_tick, .key = on_key, .event = on_event, .exit = on_exit };

const void *dock_main(int entry)
{
    (void)entry;
    dk_modules();
    bool ok = font && font->h.ver >= 2;
    for (int i = 0; i < F_N; i++) s_has_font[i] = ok && font->open_std(&s_font[i], STD_ID[i]);
    if (!dk->data_read(0, &s, sizeof s) || s.magic != MAGIC || s.nskip > NSKIP) { memset(&s, 0, sizeof s); s.magic = MAGIC; }
    cec_radio_info_t ri; radio->radio_info(&ri); s_slot = ri.cur;
    read_zones();
    if (!s.mask) for (int z = 0; z < ZONES; z++) if (s_ok[z]) { s.mask = (uint16_t)(1u << z); break; }
    show_zones();
    return &CB;
}
