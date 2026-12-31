/* menu_core.c -- Freestanding in-game Scaleform GFx options menu for GTA VI. */
#include "menu_abi.h"

#include <stddef.h>
#include <stdint.h>

_Static_assert(offsetof(struct viu_menu_hdr, orig_acquire) == 8u, "orig_acquire offset");
_Static_assert(offsetof(struct viu_menu_hdr, prev_pad) == 16u, "prev_pad offset");

struct viu_menu_hdr viu_menu_hdr = {
    .magic = VIU_MENU_HDR_MAGIC,
};

/* --- GFx Value & Object ABI (0x30 bytes, matches Scaleform GFxValue) --- */
enum {
    GFX_T_UNDEF  = 0u,
    GFX_T_BOOL   = 2u,
    GFX_T_NUMBER = 5u,
    GFX_T_STRING = 6u,
    GFX_COUNTED  = 0x40u,
};

struct gfx_value {
    uint64_t links[3];
    uint32_t type;
    uint32_t flags;
    uint64_t data;
    uint64_t extra;
};
_Static_assert(sizeof(struct gfx_value) == 0x30u, "gfx_value must be 0x30 bytes");

typedef uint8_t (*fn_gfx_invoke_t)(void *ctx, struct gfx_value *res, const char *name,
                                   const struct gfx_value *args, uint32_t count, uint64_t extra);
typedef uint8_t (*fn_gfx_set_member_t)(void *ctx, uint64_t obj, const char *name,
                                       struct gfx_value *val, uint32_t u1, uint32_t u2);
typedef uint8_t (*fn_gfx_get_var_t)(void *ctx, struct gfx_value *out, const char *name,
                                    uint32_t u1, uint32_t u2, uint32_t u3);
typedef uint8_t (*fn_gfx_get_mem_t)(void *ctx, uint64_t obj, const char *name,
                                    struct gfx_value *out, uint32_t u1, uint32_t u2);
typedef uint8_t (*fn_gfx_invoke_mem_t)(void *ctx, uint64_t obj, struct gfx_value *res,
                                       const char *name, struct gfx_value *args, uint32_t count);
typedef void (*fn_gfx_release_t)(struct gfx_value *val, uint64_t data);

static void mzero(void *dst, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    size_t i;
    for (i = 0; i < n; i++) p[i] = 0u;
}

static uint64_t rd64(uint64_t va) {
    return *(const volatile uint64_t *)va;
}

static uint64_t rd_ptr(uint64_t base, uint32_t off) {
    uint64_t v = base ? rd64(base + off) : 0ull;
    return ((v & 7ull) == 0ull) ? v : 0ull;
}

static int has_hud_asset(const char *path) {
    static const char needle[] = ",824569,";
    size_t i, j;
    if (!path)
        return 0;
    for (i = 0; i < 128u && path[i]; i++) {
        for (j = 0; needle[j] && (i + j) < 128u && path[i + j] == needle[j]; j++) {}
        if (!needle[j])
            return 1;
    }
    return 0;
}

/* --- Tiny string writer for GFx htmlText --- */
struct tw {
    char *buf;
    size_t len;
    size_t cap;
};

static void tw_init(struct tw *w, char *buf, size_t cap) {
    w->buf = buf;
    w->len = 0u;
    w->cap = cap;
    if (cap) buf[0] = '\0';
}

static void tw_ch(struct tw *w, char c) {
    if (w->len + 1u < w->cap) {
        w->buf[w->len++] = c;
        w->buf[w->len] = '\0';
    }
}

static void tw_str(struct tw *w, const char *s) {
    if (!s) return;
    while (*s) tw_ch(w, *s++);
}

static void tw_esc(struct tw *w, const char *s) {
    if (!s) return;
    while (*s) {
        if (*s == '&') tw_str(w, "&amp;");
        else if (*s == '<') tw_str(w, "&lt;");
        else if (*s == '>') tw_str(w, "&gt;");
        else tw_ch(w, *s);
        s++;
    }
}

static void tw_u32(struct tw *w, uint32_t v) {
    char tmp[16];
    size_t n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u && n < sizeof(tmp));
    while (n > 0u) tw_ch(w, tmp[--n]);
}

static void tw_html(char *out, size_t cap, const char *align, uint32_t font_num,
                    uint32_t size, const char *hex_rgb, const char *text) {
    struct tw w;
    tw_init(&w, out, cap);
    tw_str(&w, "<p align=\"");
    tw_str(&w, align);
    tw_str(&w, "\"><font face=\"$font");
    tw_u32(&w, font_num);
    tw_str(&w, "\" size=\"");
    tw_u32(&w, size);
    tw_str(&w, "\" color=\"#");
    tw_str(&w, hex_rgb);
    tw_str(&w, "\">");
    tw_esc(&w, text);
    tw_str(&w, "</font></p>");
}

/* --- GFx wrappers --- */
static struct gfx_value gv_undef(void) {
    struct gfx_value v;
    mzero(&v, sizeof(v));
    v.links[0] = UINT64_MAX;
    v.links[1] = UINT64_MAX;
    v.type = GFX_T_UNDEF;
    return v;
}

static struct gfx_value gv_bool(int b) {
    struct gfx_value v = gv_undef();
    v.type = GFX_T_BOOL;
    v.data = b ? 1ull : 0ull;
    return v;
}

static struct gfx_value gv_num(double d) {
    union { double d; uint64_t u; } cvt;
    struct gfx_value v = gv_undef();
    cvt.d = d;
    v.type = GFX_T_NUMBER;
    v.data = cvt.u;
    return v;
}

static struct gfx_value gv_str(const char *s) {
    struct gfx_value v = gv_undef();
    v.type = GFX_T_STRING;
    v.data = (uint64_t)(uintptr_t)s;
    return v;
}

static void *g_gfx_ctx = NULL;

static int gfx_create(struct gfx_value *out, const char *cls,
                      const struct gfx_value *args, uint32_t n) {
    fn_gfx_invoke_t fn = (fn_gfx_invoke_t)(uintptr_t)viu_menu_hdr.gfx_invoke;
    *out = gv_undef();
    return fn(g_gfx_ctx, out, cls, args, n, 0ull) != 0u;
}

static int gfx_open_root(struct gfx_value *out) {
    fn_gfx_get_var_t fn = (fn_gfx_get_var_t)(uintptr_t)viu_menu_hdr.gfx_get_var;
    *out = gv_undef();
    return fn(g_gfx_ctx, out, "root", 0u, 0u, 0u) != 0u;
}

static int gfx_get_mem(struct gfx_value *out, const struct gfx_value *owner, const char *name) {
    fn_gfx_get_mem_t fn = (fn_gfx_get_mem_t)(uintptr_t)viu_menu_hdr.gfx_get_mem;
    *out = gv_undef();
    return fn(g_gfx_ctx, owner->data, name, out, 0u, 0u) != 0u;
}

static void gfx_set(const struct gfx_value *obj, const char *name, struct gfx_value val) {
    fn_gfx_set_member_t fn = (fn_gfx_set_member_t)(uintptr_t)viu_menu_hdr.gfx_set_member;
    fn(g_gfx_ctx, obj->data, name, &val, 0u, 0u);
}

static int gfx_call(const struct gfx_value *obj, const char *name,
                    struct gfx_value *args, uint32_t n) {
    fn_gfx_invoke_mem_t fn = (fn_gfx_invoke_mem_t)(uintptr_t)viu_menu_hdr.gfx_invoke_mem;
    return fn(g_gfx_ctx, obj->data, NULL, name, args, n) != 0u;
}

static int gfx_add_child(const struct gfx_value *parent, const struct gfx_value *child) {
    struct gfx_value args[2];
    args[0] = *child;
    args[1] = gv_undef();
    return gfx_call(parent, "addChild", args, 1u);
}

static void gfx_draw_rect(const struct gfx_value *gfx, double x, double y, double w, double h,
                          double rad, uint32_t color, double alpha) {
    struct gfx_value a0[3], a1[7], a2[1];
    a0[0] = gv_num((double)color);
    a0[1] = gv_num(alpha);
    a0[2] = gv_undef();
    gfx_call(gfx, "beginFill", a0, 2u);

    a1[0] = gv_num(x);
    a1[1] = gv_num(y);
    a1[2] = gv_num(w);
    a1[3] = gv_num(h);
    a1[4] = gv_num(rad * 2.0);
    a1[5] = gv_num(rad * 2.0);
    a1[6] = gv_undef();
    gfx_call(gfx, "drawRoundRect", a1, 6u);

    a2[0] = gv_undef();
    gfx_call(gfx, "endFill", a2, 0u);
}

/* --- Menu options & controller state --- */
#define VIU_MENU_ROWS     18u
#define VIU_VIS_ROWS      12u

enum {
    BTN_UP     = 0x00000010u,
    BTN_RIGHT  = 0x00000020u,
    BTN_DOWN   = 0x00000040u,
    BTN_LEFT   = 0x00000080u,
    BTN_L1     = 0x00000400u,
    BTN_R1     = 0x00000800u,
    BTN_CIRCLE = 0x00002000u,
    BTN_CROSS  = 0x00004000u,
    BTN_COMBO  = BTN_L1 | BTN_R1 | BTN_DOWN,
    BTN_NAV    = BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT | BTN_CROSS | BTN_CIRCLE,
};

static struct viu_menu_cfg g_cfg;
static uint32_t g_last_host_seq = 0u;
static uint32_t g_sel = 0u;
static uint32_t g_scroll = 0u;
static uint32_t g_prev_btn = 0u;
static uint32_t g_hidden_btn = 0u;
static uint32_t g_rep_btn = 0u;
static uint32_t g_rep_ticks = 0u;
static uint32_t g_cfg_lock = 0u;
static uint32_t g_reset_banner_ticks = 0u;

static void sync_host_to_local(void) {
    uint32_t hs = __atomic_load_n(&viu_menu_hdr.host_seq, __ATOMIC_ACQUIRE);
    if (hs != g_last_host_seq) {
        g_cfg = viu_menu_hdr.host_cfg;
        g_last_host_seq = hs;
    }
}

static void publish_menu_cfg(int is_reset) {
    viu_menu_hdr.menu_cfg = g_cfg;
    if (is_reset)
        __atomic_add_fetch(&viu_menu_hdr.reset_seq, 1u, __ATOMIC_RELEASE);
    __atomic_add_fetch(&viu_menu_hdr.menu_seq, 1u, __ATOMIC_RELEASE);
}

static const char *gen_name(uint32_t generator) {
    return generator == 0u ? "MOTION" : generator == 2u ? "LSFG 4" : "FSR 3.1";
}

static uint32_t wrap_step(uint32_t cur, uint32_t count, int dir) {
    if (dir < 0) return (cur == 0u) ? (count - 1u) : (cur - 1u);
    return (cur + 1u >= count) ? 0u : (cur + 1u);
}

static uint32_t clamp_step(uint32_t cur, uint32_t lo, uint32_t hi, int step) {
    int32_t v = (int32_t)cur + step;
    if (v < (int32_t)lo) v = (int32_t)lo;
    if (v > (int32_t)hi) v = (int32_t)hi;
    return (uint32_t)v;
}

static void adjust_row(uint32_t row, int dir) {
    int is_reset = 0;
    switch (row) {
    case 0: g_cfg.fsr3_enabled = g_cfg.fsr3_enabled ? 0u : 1u; break;
    case 1: g_cfg.fsr3_generator = wrap_step(g_cfg.fsr3_generator, 3u, dir); break;
    case 2:
        g_cfg.fsr3_mode = wrap_step(g_cfg.fsr3_mode, 4u, dir);
        g_cfg.fsr3_enabled = 1u;
        if (g_cfg.fsr3_mode == 0u) { g_cfg.fsr3_anti_lag = 0u; g_cfg.fps = 30u; }
        else if (g_cfg.fsr3_mode == 1u) { g_cfg.fsr3_anti_lag = 1u; g_cfg.fps = 40u; }
        else { g_cfg.fsr3_anti_lag = 1u; g_cfg.fps = 60u; }
        break;
    case 3: g_cfg.render_res = wrap_step(g_cfg.render_res, 5u, dir); break;
    case 4: g_cfg.fsr3_anti_ghost = wrap_step(g_cfg.fsr3_anti_ghost, 3u, dir); break;
    case 5: g_cfg.fsr3_ui_masks = wrap_step(g_cfg.fsr3_ui_masks, 3u, dir); break;
    case 6: g_cfg.fsr3_overlay = wrap_step(g_cfg.fsr3_overlay, 4u, dir); break;
    case 7: g_cfg.fsr3_hud_box = clamp_step(g_cfg.fsr3_hud_box, 0u, 100u, dir * 10); break;
    case 8: g_cfg.fsr3_sharpen = clamp_step(g_cfg.fsr3_sharpen, 0u, 100u, dir * 8); break;
    case 9: g_cfg.fsr3_color = wrap_step(g_cfg.fsr3_color, 4u, dir); break;
    case 10: g_cfg.fsr3_anti_lag = g_cfg.fsr3_anti_lag ? 0u : 1u; break;
    case 11: g_cfg.fsr3_vrr_pace = wrap_step(g_cfg.fsr3_vrr_pace, 3u, dir); break;
    case 12: g_cfg.fsr3_queue = clamp_step(g_cfg.fsr3_queue, 1u, 4u, dir); break;
    case 13: g_cfg.fsr3_scenes = wrap_step(g_cfg.fsr3_scenes, 3u, dir); break;
    case 14: g_cfg.motion_blur = g_cfg.motion_blur ? 0u : 1u; break;
    case 15: g_cfg.fsr3_hdr = wrap_step(g_cfg.fsr3_hdr, 3u, dir); break;
    case 16: g_cfg.thermal_guard = g_cfg.thermal_guard ? 0u : 1u; break;
    case 17:
        if (dir >= 0) {
            is_reset = 1;
            g_reset_banner_ticks = 90u;
        }
        break;
    default: break;
    }
    publish_menu_cfg(is_reset);
}

uint32_t viu_menu_pad_hook(uint32_t held) {
    uint32_t pressed = held & ~g_prev_btn;
    uint32_t hide = g_hidden_btn;
    uint32_t open = __atomic_load_n(&viu_menu_hdr.menu_open, __ATOMIC_ACQUIRE);

    while (__atomic_exchange_n(&g_cfg_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {}
    sync_host_to_local();

    if ((held & BTN_COMBO) == BTN_COMBO && (pressed & BTN_COMBO) != 0u) {
        open = open ? 0u : 1u;
        __atomic_store_n(&viu_menu_hdr.menu_open, open, __ATOMIC_RELEASE);
        hide |= BTN_COMBO;
        g_rep_btn = 0u;
        g_rep_ticks = 0u;
    } else if (open) {
        uint32_t nav_held = held & (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT);
        uint32_t fire = pressed;
        if (nav_held != 0u && nav_held == g_rep_btn) {
            g_rep_ticks++;
            if (g_rep_ticks >= 18u && ((g_rep_ticks - 18u) % 6u) == 0u)
                fire |= nav_held;
        } else {
            g_rep_btn = nav_held;
            g_rep_ticks = 0u;
        }

        if (fire & BTN_CIRCLE) {
            open = 0u;
            __atomic_store_n(&viu_menu_hdr.menu_open, 0u, __ATOMIC_RELEASE);
        } else {
            if (fire & BTN_UP) {
                g_sel = (g_sel == 0u) ? (VIU_MENU_ROWS - 1u) : (g_sel - 1u);
            }
            if (fire & BTN_DOWN) {
                g_sel = (g_sel + 1u >= VIU_MENU_ROWS) ? 0u : (g_sel + 1u);
            }
            if (g_sel < g_scroll) g_scroll = g_sel;
            if (g_sel >= g_scroll + VIU_VIS_ROWS) g_scroll = g_sel - VIU_VIS_ROWS + 1u;

            if (fire & BTN_LEFT)  adjust_row(g_sel, -1);
            if (fire & (BTN_RIGHT | BTN_CROSS)) adjust_row(g_sel, +1);
        }
        hide |= BTN_NAV;
    }

    if (g_reset_banner_ticks > 0u)
        g_reset_banner_ticks--;

    g_prev_btn = held;
    g_hidden_btn = hide & held;
    __atomic_store_n(&g_cfg_lock, 0u, __ATOMIC_RELEASE);
    return hide;
}

/* --- GFx UI state (MUST stay in static .bss, never on stack) --- */
static struct {
    const void *holder;
    uint64_t movie;
    void *ctx;
    const void *cand_holder;
    uint64_t cand_movie;
    uint32_t cand_renders;

    struct gfx_value root;
    struct gfx_value panel;
    struct gfx_value bg;
    struct gfx_value bg_gfx;
    struct gfx_value shadow_arr;
    struct gfx_value shadow_flt;
    struct gfx_value title_txt;
    struct gfx_value hint_txt;
    struct gfx_value labels[VIU_VIS_ROWS];
    struct gfx_value vals[VIU_VIS_ROWS];
    int ready;
    uint32_t fail_wait;
} g_ui;

static uint32_t g_render_gate = 0u;

static void drop_objects(void) {
    mzero(&g_ui.root, sizeof(g_ui) - offsetof(typeof(g_ui), root));
    __atomic_store_n(&viu_menu_hdr.hud_ready, 0u, __ATOMIC_RELEASE);
}

static void *select_hud(const void *holder) {
    uint64_t movie = rd_ptr((uint64_t)(uintptr_t)holder, 0xc0u);
    uint64_t ctx   = rd_ptr(movie, 0x18u);
    uint64_t def   = rd_ptr(movie, 0x48u);
    uint64_t path  = rd_ptr(def,   0x68u);
    uint64_t stage = rd_ptr(movie, 0x58u);
    uint64_t slot  = rd_ptr(stage, 0xd8u);
    uint64_t root  = slot ? rd_ptr(slot, 0x00u) : 0ull;
    uint32_t kids  = root ? *(const volatile uint32_t *)(uintptr_t)(root + 0xe0u) : 0u;

    if (ctx && holder == g_ui.holder && movie == g_ui.movie) {
        g_ui.cand_renders = 0u;
        return (void *)(uintptr_t)ctx;
    }
    if (holder == g_ui.holder) {
        drop_objects();
        g_ui.holder = NULL;
        g_ui.movie = 0ull;
        g_ui.ctx = NULL;
    }
    if (!ctx || kids < 10u || !has_hud_asset((const char *)(uintptr_t)path))
        return NULL;

    if (holder != g_ui.cand_holder || movie != g_ui.cand_movie) {
        g_ui.cand_holder = holder;
        g_ui.cand_movie = movie;
        g_ui.cand_renders = 0u;
    }
    if (++g_ui.cand_renders < 60u)
        return NULL;

    drop_objects();
    g_ui.holder = holder;
    g_ui.movie = movie;
    g_ui.ctx = (void *)(uintptr_t)ctx;
    g_ui.cand_renders = 0u;
    return g_ui.ctx;
}

static int make_tf(struct gfx_value *tf, const struct gfx_value *parent, const struct gfx_value *filters) {
    struct gfx_value args[1];
    args[0] = gv_undef();
    if (!gfx_create(tf, "flash.text.TextField", args, 0u))
        return 0;
    gfx_set(tf, "embedFonts", gv_bool(1));
    gfx_set(tf, "wordWrap", gv_bool(0));
    gfx_set(tf, "multiline", gv_bool(0));
    gfx_set(tf, "selectable", gv_bool(0));
    gfx_set(tf, "mouseEnabled", gv_bool(0));
    gfx_set(tf, "visible", gv_bool(0));
    if (!gfx_add_child(parent, tf))
        return 0;
    gfx_set(tf, "filters", *filters);
    return 1;
}

static int prepare_ui(void) {
    struct gfx_value empty[1];
    struct gfx_value sh_args[12];
    struct gfx_value push_args[2];
    uint32_t i;

    if (g_ui.ready)
        return 1;
    if (g_ui.fail_wait > 0u) {
        g_ui.fail_wait--;
        return 0;
    }

    empty[0] = gv_undef();
    if (!gfx_open_root(&g_ui.root) ||
        !gfx_create(&g_ui.panel, "flash.display.Sprite", empty, 0u) ||
        !gfx_add_child(&g_ui.root, &g_ui.panel) ||
        !gfx_create(&g_ui.bg, "flash.display.Shape", empty, 0u) ||
        !gfx_add_child(&g_ui.panel, &g_ui.bg) ||
        !gfx_get_mem(&g_ui.bg_gfx, &g_ui.bg, "graphics") ||
        !gfx_create(&g_ui.shadow_arr, "Array", empty, 0u)) {
        drop_objects();
        g_ui.fail_wait = 60u;
        return 0;
    }

    sh_args[0]  = gv_num(3.0);
    sh_args[1]  = gv_num(45.0);
    sh_args[2]  = gv_num(0.0);
    sh_args[3]  = gv_num(0.75);
    sh_args[4]  = gv_num(7.0);
    sh_args[5]  = gv_num(7.0);
    sh_args[6]  = gv_num(1.2);
    sh_args[7]  = gv_num(2.0);
    sh_args[8]  = gv_num(0.0);
    sh_args[9]  = gv_num(0.0);
    sh_args[10] = gv_num(0.0);
    sh_args[11] = gv_undef();
    if (!gfx_create(&g_ui.shadow_flt, "flash.filters.DropShadowFilter", sh_args, 11u)) {
        drop_objects();
        g_ui.fail_wait = 60u;
        return 0;
    }
    push_args[0] = g_ui.shadow_flt;
    push_args[1] = gv_undef();
    gfx_call(&g_ui.shadow_arr, "push", push_args, 1u);

    if (!make_tf(&g_ui.title_txt, &g_ui.panel, &g_ui.shadow_arr) ||
        !make_tf(&g_ui.hint_txt, &g_ui.panel, &g_ui.shadow_arr)) {
        drop_objects();
        g_ui.fail_wait = 60u;
        return 0;
    }
    for (i = 0; i < VIU_VIS_ROWS; i++) {
        if (!make_tf(&g_ui.labels[i], &g_ui.panel, &g_ui.shadow_arr) ||
            !make_tf(&g_ui.vals[i], &g_ui.panel, &g_ui.shadow_arr)) {
            drop_objects();
            g_ui.fail_wait = 60u;
            return 0;
        }
    }

    gfx_set(&g_ui.panel, "visible", gv_bool(0));
    g_ui.ready = 1;
    __atomic_store_n(&viu_menu_hdr.hud_ready, 1u, __ATOMIC_RELEASE);
    return 1;
}

static void place_tf(const struct gfx_value *tf, double x, double y, double w, double h,
                     const char *html, int vis) {
    gfx_set(tf, "x", gv_num(x));
    gfx_set(tf, "y", gv_num(y));
    gfx_set(tf, "width", gv_num(w));
    gfx_set(tf, "height", gv_num(h));
    gfx_set(tf, "htmlText", gv_str(html));
    gfx_set(tf, "visible", gv_bool(vis));
}

static void format_row(uint32_t row, const struct viu_menu_cfg *c,
                       const char **out_label, char *val_buf, size_t val_cap) {
    struct tw w;
    static const char *const k_modes[]  = { "30 -> 60", "40 -> 120", "60 -> 120", "Unlocked" };
    static const char *const k_res[]    = { "Auto", "1080p", "1188p", "1260p", "1440p" };
    static const char *const k_ag[]     = { "Stock", "Clean", "Strong" };
    static const char *const k_ui[]     = { "Off", "Exact 4K", "Debug" };
    static const char *const k_ovl[]    = { "Off", "FPS", "Stats", "Graph" };
    static const char *const k_col[]    = { "Off", "Subtle", "Vivid", "Cinema" };
    static const char *const k_vrr[]    = { "Off", "Auto", "Force" };
    static const char *const k_scn[]    = { "REAL", "BLEND", "MIXED" };
    static const char *const k_hdr[]    = { "Auto", "10-bit", "8-bit" };

    tw_init(&w, val_buf, val_cap);
    switch (row) {
    case 0:  *out_label = "Frame Generation"; tw_str(&w, c->fsr3_enabled ? "ON" : "OFF"); break;
    case 1:  *out_label = "Generator";        tw_str(&w, gen_name(c->fsr3_generator)); break;
    case 2:  *out_label = "Frame Rate Mode";  tw_str(&w, k_modes[c->fsr3_mode <= 3u ? c->fsr3_mode : 0u]); break;
    case 3:  *out_label = "Internal Res (Restart)"; tw_str(&w, k_res[c->render_res <= 4u ? c->render_res : 0u]); break;
    case 4:  *out_label = "Anti-Ghosting";    tw_str(&w, k_ag[c->fsr3_anti_ghost <= 2u ? c->fsr3_anti_ghost : 1u]); break;
    case 5:  *out_label = "Exact 4K UI Masks";tw_str(&w, k_ui[c->fsr3_ui_masks <= 2u ? c->fsr3_ui_masks : 1u]); break;
    case 6:  *out_label = "Top-Right HUD";    tw_str(&w, k_ovl[c->fsr3_overlay <= 3u ? c->fsr3_overlay : 0u]); break;
    case 7:  *out_label = "HUD Backdrop";     tw_u32(&w, c->fsr3_hud_box); tw_ch(&w, '%'); break;
    case 8:  *out_label = "Sharpening";       tw_u32(&w, c->fsr3_sharpen); tw_ch(&w, '%'); break;
    case 9:  *out_label = "Color Boost";      tw_str(&w, k_col[c->fsr3_color <= 3u ? c->fsr3_color : 0u]); break;
    case 10: *out_label = "Anti-Lag Pacer";   tw_str(&w, c->fsr3_anti_lag ? "ON" : "OFF"); break;
    case 11: *out_label = "VRR Pacing";       tw_str(&w, k_vrr[c->fsr3_vrr_pace <= 2u ? c->fsr3_vrr_pace : 1u]); break;
    case 12: *out_label = "Flip Queue";       tw_u32(&w, c->fsr3_queue); break;
    case 13: *out_label = "Scene Cuts";       tw_str(&w, k_scn[c->fsr3_scenes <= 2u ? c->fsr3_scenes : 0u]); break;
    case 14: *out_label = "Motion Blur";      tw_str(&w, c->motion_blur ? "ON" : "OFF"); break;
    case 15: *out_label = "HDR Output";       tw_str(&w, k_hdr[c->fsr3_hdr <= 2u ? c->fsr3_hdr : 0u]); break;
    case 16: *out_label = "Thermal Guard";    tw_str(&w, c->thermal_guard ? "ON" : "OFF"); break;
    case 17: *out_label = "Reset Defaults";   tw_str(&w, g_reset_banner_ticks ? "Reset!" : "Press X"); break;
    default: *out_label = ""; break;
    }
}

void viu_menu_render_hook(void *holder) {
    void *movie;
    uint32_t open, i;
    struct viu_menu_cfg c;
    uint32_t sel, scroll;
    char hdr_txt[96], html[256], vbuf[48];
    struct tw w;

    if (__atomic_exchange_n(&g_render_gate, 1u, __ATOMIC_ACQUIRE) != 0u)
        return;

    movie = holder ? select_hud(holder) : NULL;
    g_gfx_ctx = movie;
    if (!movie || !prepare_ui()) {
        __atomic_store_n(&g_render_gate, 0u, __ATOMIC_RELEASE);
        return;
    }

    open = __atomic_load_n(&viu_menu_hdr.menu_open, __ATOMIC_ACQUIRE);
    if (!open) {
        gfx_set(&g_ui.panel, "visible", gv_bool(0));
        __atomic_store_n(&g_render_gate, 0u, __ATOMIC_RELEASE);
        return;
    }

    while (__atomic_exchange_n(&g_cfg_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {}
    sync_host_to_local();
    c = g_cfg;
    sel = g_sel;
    scroll = g_scroll;
    __atomic_store_n(&g_cfg_lock, 0u, __ATOMIC_RELEASE);

    /* 3840x2160 stage coordinates: sleek top-right card */
    const double px = 2940.0, py = 180.0, pw = 800.0, hdr_h = 92.0, row_h = 62.0, foot_h = 54.0;
    const double ph = hdr_h + (double)VIU_VIS_ROWS * row_h + foot_h + 20.0;

    {
        struct gfx_value clr[1];
        clr[0] = gv_undef();
        gfx_call(&g_ui.bg_gfx, "clear", clr, 0u);
    }

    gfx_draw_rect(&g_ui.bg_gfx, px, py, pw, ph, 16.0, 0x0B0E14u, 0.88);
    gfx_draw_rect(&g_ui.bg_gfx, px, py, pw, hdr_h, 16.0, 0x151D2Bu, 0.96);
    gfx_draw_rect(&g_ui.bg_gfx, px, py + hdr_h - 4.0, pw, 4.0, 0.0, 0x38E8F5u, 0.90);

    /* Header text */
    tw_init(&w, hdr_txt, sizeof(hdr_txt));
    tw_str(&w, "VI-UNLOCK v");
    tw_str(&w, viu_menu_hdr.version);
    tw_str(&w, "   [");
    tw_str(&w, c.fsr3_enabled ? gen_name(c.fsr3_generator) : "OFF");
    if (viu_menu_hdr.shown_fps > 0u) {
        tw_str(&w, " ");
        tw_u32(&w, viu_menu_hdr.game_fps);
        tw_str(&w, ">");
        tw_u32(&w, viu_menu_hdr.shown_fps);
    }
    tw_str(&w, "]");
    tw_html(html, sizeof(html), "left", 14u, 32u, "38E8F5", hdr_txt);
    place_tf(&g_ui.title_txt, px + 26.0, py + 24.0, pw - 52.0, 52.0, html, 1);

    /* Rows */
    for (i = 0; i < VIU_VIS_ROWS; i++) {
        uint32_t idx = scroll + i;
        double ry = py + hdr_h + 10.0 + (double)i * row_h;
        const char *lbl = "";
        int is_sel = (idx == sel);

        if (idx >= VIU_MENU_ROWS) {
            gfx_set(&g_ui.labels[i], "visible", gv_bool(0));
            gfx_set(&g_ui.vals[i], "visible", gv_bool(0));
            continue;
        }
        if (is_sel) {
            gfx_draw_rect(&g_ui.bg_gfx, px + 12.0, ry + 2.0, pw - 24.0, row_h - 4.0, 10.0, 0x38E8F5u, 0.22);
            gfx_draw_rect(&g_ui.bg_gfx, px + 12.0, ry + 8.0, 6.0, row_h - 16.0, 3.0, 0x38E8F5u, 0.95);
        }
        format_row(idx, &c, &lbl, vbuf, sizeof(vbuf));
        tw_html(html, sizeof(html), "left", 15u, 27u, is_sel ? "FFFFFF" : "C6D0E0", lbl);
        place_tf(&g_ui.labels[i], px + 30.0, ry + 11.0, pw - 260.0, 44.0, html, 1);

        tw_html(html, sizeof(html), "right", 14u, 27u, is_sel ? "34E699" : "38E8F5", vbuf);
        place_tf(&g_ui.vals[i], px + pw - 260.0, ry + 11.0, 232.0, 44.0, html, 1);
    }

    /* Footer */
    {
        double fy = py + ph - foot_h;
        gfx_draw_rect(&g_ui.bg_gfx, px, fy, pw, foot_h, 12.0, 0x101520u, 0.90);
        tw_html(html, sizeof(html), "center", 15u, 21u, "8EA0B8",
                "Up/Down: Select   Left/Right or X: Change   O / L1+R1+Down: Close");
        place_tf(&g_ui.hint_txt, px + 14.0, fy + 11.0, pw - 28.0, 36.0, html, 1);
    }

    gfx_set(&g_ui.panel, "visible", gv_bool(1));
    __atomic_store_n(&g_render_gate, 0u, __ATOMIC_RELEASE);
}

/* ============================================================================
 * Native GTA VI Pause -> Settings -> VI-UNLOCK tab (01.003.001 & 01.002.001)
 * ============================================================================ */

#define VIU_GTAB_PAGE      0x56495550u /* "VIUP" */
#define VIU_GTAB_NAME      0x56495554u /* "VIUT" */
#define VIU_GTAB_TITLE_KEY 0x56495501u
#define VIU_GTAB_SEC_BASE  0x56495510u
#define VIU_GTAB_ROW_BASE  0x56495520u /* 2*i = title, 2*i+1 = desc */
#define VIU_GTAB_MAX_LBLS  (1u + 3u + 2u * VIU_GTAB_ROWS)

struct gtab_text_obj {
    uint64_t vtable;
    const char *text;
};

struct gtab_label {
    uint32_t key;
    uint32_t pad;
    struct gtab_text_obj *obj;
};

struct gtab_row_spec {
    uint32_t sec_idx;
    uint32_t max_val;
    uint32_t min_val;
    uint32_t step;
    uint32_t def_val;
    const char *title;
    const char *desc;
};

static const struct gtab_row_spec k_gtab_rows[VIU_GTAB_ROWS] = {
    { 0u, 1u,   0u, 0u, 1u, "Frame Generation",    "Enable VI-unlock frame generation (FSR 3.1, MOTION or LSFG 4)." },
    { 0u, 2u,   0u, 1u, 1u, "Generator",           "0 = MOTION (native motion-vector warp), 1 = AMD FSR 3.1 (least GPU time), 2 = LSFG 4 (needs your own pack file)." },
    { 0u, 3u,   0u, 1u, 0u, "Frame Rate Mode",     "0 = 30->60 (60Hz), 1 = 40->120 (120Hz), 2 = 60->120 (Pro 120Hz), 3 = Unlocked." },
    { 0u, 4u,   0u, 1u, 0u, "Internal Resolution", "0 = Auto (1080p Base / Stock Pro), 1 = 1080p, 2 = 1188p, 3 = 1260p, 4 = 1440p. Restart GTA VI to apply." },
    { 1u, 2u,   0u, 1u, 1u, "Anti-Ghosting",       "0 = Stock, 1 = Clean (removes character outline halos), 2 = Strong." },
    { 1u, 2u,   0u, 1u, 1u, "Exact 4K UI Masks",   "0 = Off, 1 = Exact 4K UI Masks (keeps minimap and HUD sharp), 2 = Debug Magenta." },
    { 1u, 3u,   0u, 1u, 0u, "Top-Right FPS HUD",   "0 = Off, 1 = FPS counter, 2 = Stats, 3 = Frame graph." },
    { 1u, 100u, 0u, 10u,0u, "HUD Backdrop %",      "Opacity % of top-right HUD box (0 = clean floating text)." },
    { 1u, 100u, 0u, 4u, 40u,"Sharpening %",        "Post-pass sharpening strength %." },
    { 1u, 3u,   0u, 1u, 0u, "Color Boost",         "0 = Off, 1 = Subtle, 2 = Vivid, 3 = Cinema." },
    { 2u, 1u,   0u, 0u, 0u, "Anti-Lag Pacer",      "Pre-input controller pacer for lower latency (best on 120Hz)." },
    { 2u, 2u,   0u, 1u, 1u, "VRR Pacing",          "0 = Off, 1 = Auto VRR, 2 = Force VRR." },
    { 2u, 4u,   1u, 1u, 2u, "Flip Queue Depth",    "1 = lowest lag, 2 = default, 3-4 = smoother pacing." },
    { 2u, 2u,   0u, 1u, 0u, "Scene Cuts & Menus",  "0 = REAL (cleanest cuts and pause), 1 = BLEND, 2 = MIXED." },
    { 2u, 1u,   0u, 0u, 0u, "Motion Blur",         "In-game motion blur (active when Frame Generation is Off)." },
    { 2u, 2u,   0u, 1u, 0u, "HDR Output",          "0 = Auto, 1 = Force 10-bit, 2 = Force 8-bit." },
    { 2u, 1u,   0u, 0u, 1u, "Thermal Warning",     "Show PS5 notification if CPU reaches 82 C." },
};

static const uint32_t k_gt_field_offs[17] = {
    0x00u, 0x08u, 0x10u, 0x14u, 0x18u, 0x20u, 0x24u, 0x28u, 0x2cu,
    0x30u, 0x34u, 0x38u, 0x3cu, 0x40u, 0x44u, 0x48u, 0x4cu
};

static struct {
    uint32_t inited;
    uint32_t lock;
    uint64_t text_vt[8];
    uint64_t attr_vt[3];
    uint8_t  tabdef[48];
    uint8_t  ctx[192];
    struct gtab_text_obj text_objs[VIU_GTAB_MAX_LBLS];
    struct gtab_label    labels[VIU_GTAB_MAX_LBLS];
    uint32_t label_count;
    uint32_t rowrecs[VIU_GTAB_ROWS][20];
    uint8_t  blocks[VIU_GTAB_ROWS][104];
} g_gtab;

static uint64_t viu_gtab_ret0(void) {
    return 0ull;
}

static const char *viu_gtab_text_get(void *obj) {
    return ((const struct gtab_text_obj *)obj)->text;
}

static void *viu_gtab_attr_get(void *attr_obj, uint32_t field_id) {
    uint8_t *rec = *(uint8_t *const *)((const uint8_t *)attr_obj + 8u);
    uint32_t i;
    for (i = 0u; i < 17u; i++) {
        uint64_t fptr = viu_menu_hdr.gt_fields[i];
        if (fptr && *(const volatile uint32_t *)(uintptr_t)fptr == field_id)
            return rec + k_gt_field_offs[i];
    }
    return NULL;
}

static uint32_t viu_gtab_attr_has(void *attr_obj, uint32_t field_id) {
    return viu_gtab_attr_get(attr_obj, field_id) != NULL ? 1u : 0u;
}

static void gtab_add_label(uint32_t key, const char *str) {
    uint32_t idx = g_gtab.label_count;
    if (idx >= VIU_GTAB_MAX_LBLS)
        return;
    g_gtab.text_objs[idx].vtable = (uint64_t)(uintptr_t)g_gtab.text_vt;
    g_gtab.text_objs[idx].text   = str;
    g_gtab.labels[idx].key = key;
    g_gtab.labels[idx].obj = &g_gtab.text_objs[idx];
    g_gtab.label_count = idx + 1u;
}

static void gtab_ensure_init(void) {
    static const char *const k_sec_names[3] = {
        "Frame Generation",
        "Image and HUD",
        "Pacing and System",
    };
    static const uint32_t k_sec_prio[3] = { 30u, 20u, 10u };
    uint32_t i;

    if (__atomic_load_n(&g_gtab.inited, __ATOMIC_ACQUIRE) != 0u)
        return;
    while (__atomic_exchange_n(&g_gtab.lock, 1u, __ATOMIC_ACQUIRE) != 0u) {}
    if (g_gtab.inited == 0u) {
        for (i = 0u; i < 8u; i++)
            g_gtab.text_vt[i] = (uint64_t)(uintptr_t)viu_gtab_ret0;
        g_gtab.text_vt[2] = (uint64_t)(uintptr_t)viu_gtab_text_get;

        g_gtab.attr_vt[0] = (uint64_t)(uintptr_t)viu_gtab_attr_has;
        g_gtab.attr_vt[1] = (uint64_t)(uintptr_t)viu_gtab_attr_get;
        g_gtab.attr_vt[2] = viu_menu_hdr.gt_attr_slot2;

        mzero(g_gtab.tabdef, sizeof(g_gtab.tabdef));
        *(uint64_t *)(g_gtab.tabdef + 0x00u) = viu_menu_hdr.gt_tab_def_ptr;
        *(uint32_t *)(g_gtab.tabdef + 0x18u) = VIU_GTAB_PAGE;
        *(uint32_t *)(g_gtab.tabdef + 0x1cu) = VIU_GTAB_NAME;
        *(uint32_t *)(g_gtab.tabdef + 0x20u) = VIU_GTAB_TITLE_KEY;
        *(uint32_t *)(g_gtab.tabdef + 0x24u) = 0xe4df46d5u;

        mzero(g_gtab.ctx, sizeof(g_gtab.ctx));
        *(uint64_t *)(g_gtab.ctx + 0x00u) = (uint64_t)(uintptr_t)(g_gtab.ctx + 0x20u);
        *(uint64_t *)(g_gtab.ctx + 0x08u) = (uint64_t)(uintptr_t)(g_gtab.ctx + 0x20u);

        g_gtab.label_count = 0u;
        gtab_add_label(VIU_GTAB_TITLE_KEY, "VI-UNLOCK");
        for (i = 0u; i < 3u; i++)
            gtab_add_label(VIU_GTAB_SEC_BASE + i, k_sec_names[i]);

        for (i = 0u; i < VIU_GTAB_ROWS; i++) {
            const struct gtab_row_spec *r = &k_gtab_rows[i];
            uint32_t tkey = VIU_GTAB_ROW_BASE + i * 2u;
            uint32_t dkey = tkey + 1u;
            uint32_t *rec = g_gtab.rowrecs[i];
            uint8_t *blk = g_gtab.blocks[i];

            gtab_add_label(tkey, r->title);
            gtab_add_label(dkey, r->desc);

            mzero(rec, sizeof(g_gtab.rowrecs[i]));
            rec[0]  = VIU_GTAB_PAGE;
            rec[1]  = VIU_GTAB_PAGE;
            rec[2]  = VIU_GTAB_SEC_BASE + r->sec_idx;
            rec[3]  = k_sec_prio[r->sec_idx];
            rec[4]  = tkey;
            rec[5]  = dkey;
            rec[6]  = (r->max_val > 1u) ? 1u : 0u; /* 0 = Toggle, 1 = Slider */
            rec[9]  = 0x3e8u - i;
            rec[10] = r->min_val;
            rec[11] = r->max_val;
            rec[12] = (r->max_val > 1u) ? r->step : 0u;

            mzero(blk, sizeof(g_gtab.blocks[i]));
            *(uint64_t *)(blk + 0x00u) = (uint64_t)(uintptr_t)(blk + 0x18u);
            *(uint64_t *)(blk + 0x10u) = (uint64_t)(uintptr_t)&viu_menu_hdr.gtab_values[i];
            *(uint64_t *)(blk + 0x18u) = viu_menu_hdr.gt_member_vt;
            *(uint64_t *)(blk + 0x20u) = (uint64_t)(uintptr_t)(blk + 0x28u);
            *(uint64_t *)(blk + 0x28u) = (uint64_t)(uintptr_t)(blk + 0x58u);
            *(uint32_t *)(blk + 0x40u) = 0x56495600u + i;
            blk[0x44u] = (r->max_val > 1u) ? 6u : 0u; /* 0 = bool, 6 = u32 */
            *(uint16_t *)(blk + 0x46u) = 1u;
            *(uint16_t *)(blk + 0x48u) = 0xffffu;
            *(double *)(blk + 0x4cu)   = (double)r->def_val;
            *(uint64_t *)(blk + 0x58u) = (uint64_t)(uintptr_t)g_gtab.attr_vt;
            *(uint64_t *)(blk + 0x60u) = (uint64_t)(uintptr_t)rec;
        }
        __atomic_store_n(&g_gtab.inited, 1u, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_gtab.lock, 0u, __ATOMIC_RELEASE);
}

void *viu_gtab_text_lookup(uint32_t key) {
    uint32_t i;
    if (!viu_menu_hdr.gtab_active)
        return NULL;
    if ((key & 0xffffff00u) != 0x56495500u)
        return NULL;
    gtab_ensure_init();
    for (i = 0u; i < g_gtab.label_count; i++) {
        if (g_gtab.labels[i].key == key)
            return g_gtab.labels[i].obj;
    }
    return NULL;
}

void viu_gtab_tab_list(void *tab_list, const uint32_t *open_idx_ptr) {
    typedef void *(*fn_alloc_t)(uint32_t size);
    typedef void  (*fn_make_t)(void *tab);
    typedef void  (*fn_add_t)(void *list, void *tab);
    fn_alloc_t alloc_fn;
    fn_make_t  make_fn;
    fn_add_t   add_fn;
    uint8_t *tab;
    uint32_t i, open_idx, cur_cnt;

    if (!viu_menu_hdr.gtab_active || !tab_list)
        return;
    gtab_ensure_init();
    alloc_fn = (fn_alloc_t)(uintptr_t)viu_menu_hdr.gt_tab_alloc;
    make_fn  = (fn_make_t)(uintptr_t)viu_menu_hdr.gt_tab_make;
    add_fn   = (fn_add_t)(uintptr_t)viu_menu_hdr.gt_tab_add;
    tab = (uint8_t *)alloc_fn(0x40u);
    if (!tab)
        return;
    *(uint64_t *)(tab + 0x08u) = 0ull;
    make_fn(tab);
    *(uint64_t *)(tab + 0x00u) = viu_menu_hdr.gt_tab_class;
    for (i = 0u; i < 48u; i++)
        tab[0x10u + i] = g_gtab.tabdef[i];
    open_idx = open_idx_ptr ? *open_idx_ptr : 0xffffffffu;
    cur_cnt  = *(const volatile uint32_t *)((const uint8_t *)tab_list + 0x1cu);
    tab[0x38u] = (open_idx == cur_cnt) ? 1u : 0u;
    add_fn(tab_list, tab);
}

void viu_gtab_tab_rows(void *r12) {
    typedef void (*fn_add_row_t)(void *ctx, void *block);
    fn_add_row_t add_row;
    uint32_t i;

    if (!viu_menu_hdr.gtab_active || !r12)
        return;
    gtab_ensure_init();
    add_row = (fn_add_row_t)(uintptr_t)viu_menu_hdr.gt_add_row;
    *(uint32_t *)(g_gtab.ctx + 0x10u) = *(const volatile uint32_t *)((const uint8_t *)r12 + 0x22cu);
    *(uint64_t *)(g_gtab.ctx + 0x18u) = (uint64_t)(uintptr_t)r12;
    for (i = 0u; i < VIU_GTAB_ROWS; i++)
        add_row(g_gtab.ctx, g_gtab.blocks[i]);
}
