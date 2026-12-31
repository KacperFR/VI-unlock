/* fsr3_host.c -- VI-unlock FSR 3.1 runtime manager (GTA VI 01.003.001 & 01.000-01.002).
 * Credit: PS5 FSR 3.1 core engine from ps5-fgng (GPL-3.0). */
#include "fsr3_host.h"
#include "../ps5/log.h"
#include "../ps5/proc.h"

#include "abi/common/ng_abi.h"
#include "abi/common/ng_pace.h"
#include "abi/common/ng_spare.h"
#include "abi/common/ng_game.h"
#include "abi/loader/uiscan.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef HOST_TEST
#include <sys/stat.h>
#include <unistd.h>
#include "../gen_fsr3_blobs.h"
_Static_assert(sizeof(VIU_FSR3_REGSTUB_BIN)   <= (VIU_OFF_STUB - VIU_OFF_REGSTUB), "regstub exceeds bundle slot");
_Static_assert(sizeof(VIU_FSR3_STUB_BIN)      <= (VIU_OFF_APPLYSTUB - VIU_OFF_STUB), "stub exceeds bundle slot");
_Static_assert(sizeof(VIU_FSR3_APPLYSTUB_BIN) <= (VIU_OFF_PADSTUB - VIU_OFF_APPLYSTUB), "applystub exceeds bundle slot");
_Static_assert(sizeof(VIU_FSR3_PADSTUB_BIN)   <= (VIU_BUNDLE_SIZE - VIU_OFF_PADSTUB), "padstub exceeds bundle slot");
_Static_assert(sizeof(VIU_FSR3_CORE_IMG)      >= 500000u, "core.img unexpectedly small");
extern int64_t  sceKernelGetDirectMemorySize(void);
extern uint64_t sceKernelGetTscFrequency(void);
#endif

#define VIU_CORE_DIR         "/data/vi-unlock"
#define VIU_CORE_IMG_PATH    "/data/vi-unlock/core.img"
#define VIU_PACK_PATH        "/data/vi-unlock/lsfg4.ngp" /* the user's own; the core opens it (tools/fetch_fsr3_blobs.py) */
#define VIU_UI_MEM_PATH      "/data/vi-unlock/uimask-ok.txt"
#define VIU_DISPLAY_BYTES    33423360u /* 3840 x 2176 x 4 */
#define VIU_STOCK_STEP_BITS  0x3d088889u /* 1/30f */
#define VIU_CAVE_MAP_MAGIC   0x5649554341564531ull /* "VIUCAVE1" */
#define VIU_CAVE_MAP_OFFSET  0xf10u

struct viu_cave_map {
    uint64_t magic;
    uint64_t regstub_va;
    uint64_t stub_va;
    uint64_t applystub_va;
    uint64_t padstub_va;
};

#ifndef HOST_TEST
_Static_assert(VIU_CAVE_MAP_OFFSET >= NG_SPARE_PATCH_LO + 0x10u &&
               VIU_CAVE_MAP_OFFSET + sizeof(struct viu_cave_map) <= NG_SPARE_PATCH_HI,
               "cave_map overlaps NG spare patch window");
#endif

static struct {
    enum viu_fsr3_state state;
    uint32_t  pid;
    long long start_us;
    uint64_t  base;
    uint64_t  shared_at;
    uint64_t  cave_va;
    uint64_t  regstub_va;
    uint64_t  stub_va;
    uint64_t  applystub_va;
    uint64_t  padstub_va;
    uint64_t  flip_slot_va;
    uint64_t  flip_orig;
    uint64_t  apply_slot_va;
    uint64_t  apply_orig;
    uint64_t  pad_slot_va;
    uint64_t  pad_orig;
    uint64_t  image_sum;
    uint64_t  region_bytes;
    int       fenced;
    int       is_pro;
    int       apply_is_pssr;
    int       apply_hooked;
    int       apply_checked;
    int       pad_hooked;
    int       ui_on;
    int       hz120_granted;
    int       hz120_notified;
    int       cfg_dirty;
    uint32_t  active_mode;
    uint32_t  pending_mode;
    int       mode_change_pending;
    uint32_t  mode_change_seq;
    unsigned long state_t0_ms;
    unsigned long last_poll_ms;
    unsigned long last_ui_ms;
    unsigned long last_stats_ms;
    unsigned long last_log_ms;
    uint32_t  stats_seq;
    struct ng_cfg cfg_sent;
    struct viu_fsr3_telemetry telem;
} g_eng;

static void viu_ng_defaults(struct ng_cfg *cfg) {
#define NG_SWITCH(name, cls, def, min, max, shader, text) cfg->name = (def);
#include "abi/switches/switches.def"
#undef NG_SWITCH
}

void viu_fsr3_fill_cfg(struct ng_cfg *out, const struct viu_config *cfg) {
    viu_ng_defaults(out);
    if (!cfg)
        return;
    out->enabled     = cfg->fsr3_enabled ? 1 : 0;
    out->generator   = (cfg->fsr3_generator <= VIU_GEN_LSFG4) ? (int32_t)cfg->fsr3_generator : 1; /* 0 = MOTION, 1 = FSR 3.1, 2 = LSFG 4 (tools/fetch_fsr3_blobs.py GEN_PICK) */
    out->mode        = (cfg->fsr3_mode <= 3u) ? (int32_t)cfg->fsr3_mode : 0;
    out->sharpen     = (cfg->fsr3_sharpen <= 100u) ? (int32_t)cfg->fsr3_sharpen : 40;
    out->color       = (cfg->fsr3_color <= 3u) ? (int32_t)cfg->fsr3_color : 0;
    out->scenes      = (cfg->fsr3_scenes <= 2u) ? (int32_t)cfg->fsr3_scenes : 0;
    out->hud         = (cfg->fsr3_hud <= 2u) ? (int32_t)cfg->fsr3_hud : 0;
    out->ui_masks    = (cfg->fsr3_ui_masks <= 2u) ? (int32_t)cfg->fsr3_ui_masks : 1;
    out->anti_lag    = cfg->fsr3_anti_lag ? 1 : 0;
    out->fps_counter = (cfg->fsr3_overlay <= 3u) ? (int32_t)cfg->fsr3_overlay : 0;
    out->counter_box = (cfg->fsr3_hud_box <= 100u) ? (int32_t)cfg->fsr3_hud_box : 0;
    out->hdr         = (cfg->fsr3_hdr <= 2u) ? (int32_t)cfg->fsr3_hdr : 0;
    out->queue       = (cfg->fsr3_queue >= 1u && cfg->fsr3_queue <= 4u) ? (int32_t)cfg->fsr3_queue : 2;
    out->vrr_pace    = (cfg->fsr3_vrr_pace <= 2u) ? (int32_t)cfg->fsr3_vrr_pace : 1;
    /* Live FSR 3.1 anti-ghosting tuning */
    if (cfg->fsr3_anti_ghost == 1u) {
        out->pan_fix    = 74;
        out->same_place = 1;
        out->hold_fix   = 11;
        out->snap_once  = 1;
    } else if (cfg->fsr3_anti_ghost == 2u) {
        out->pan_fix    = 75;
        out->same_place = 1;
        out->hold_fix   = 27;
        out->snap_once  = 1;
        out->scope_cut  = 25;
    }
    /* VI-unlock owns Web UI & config */
    out->web         = 0;
    out->web_qr      = 0;
    out->game_menu   = 0;
    out->report      = 0;
    out->pause_mark  = 0;
    out->xml_patches = 0;
    out->preset      = 0;
}

static int patch_placeholder(uint8_t *buf, size_t len, uint64_t pat, uint64_t val) {
    size_t i;
    int n = 0;
    if (!buf || len < 8u)
        return 0;
    for (i = 0; i + 8u <= len; i++) {
        if (memcmp(buf + i, &pat, 8u) == 0) {
            memcpy(buf + i, &val, 8u);
            n++;
            i += 7u;
        }
    }
    return n;
}

int viu_fsr3_build_bundle(uint8_t bundle[VIU_BUNDLE_SIZE], uint64_t shared_at,
                          const uint8_t *regstub, size_t regstub_len,
                          const uint8_t *stub, size_t stub_len,
                          const uint8_t *applystub, size_t applystub_len,
                          const uint8_t *padstub, size_t padstub_len) {
    if (!bundle || !shared_at || !regstub || !stub || !applystub || !padstub)
        return 0;
    if (regstub_len > (VIU_OFF_STUB - VIU_OFF_REGSTUB) ||
        stub_len > (VIU_OFF_APPLYSTUB - VIU_OFF_STUB) ||
        applystub_len > (VIU_OFF_PADSTUB - VIU_OFF_APPLYSTUB) ||
        padstub_len > (VIU_BUNDLE_SIZE - VIU_OFF_PADSTUB))
        return 0;

    memset(bundle, 0xcc, VIU_BUNDLE_SIZE);
    memcpy(bundle + VIU_OFF_REGSTUB,   regstub,   regstub_len);
    memcpy(bundle + VIU_OFF_STUB,      stub,      stub_len);
    memcpy(bundle + VIU_OFF_APPLYSTUB, applystub, applystub_len);
    memcpy(bundle + VIU_OFF_PADSTUB,   padstub,   padstub_len);

    if (patch_placeholder(bundle + VIU_OFF_REGSTUB,   regstub_len,   NG_REGSTUB_PLACEHOLDER,   shared_at + NG_LAUNCH_OFFSET) != 1) return 0;
    if (patch_placeholder(bundle + VIU_OFF_STUB,      stub_len,      NG_STUB_PLACEHOLDER,      shared_at) != 1) return 0;
    if (patch_placeholder(bundle + VIU_OFF_APPLYSTUB, applystub_len, NG_APPLYSTUB_PLACEHOLDER, shared_at + NG_APPLY_OFFSET) != 1) return 0;
    if (patch_placeholder(bundle + VIU_OFF_PADSTUB,   padstub_len,   NG_PADSTUB_PLACEHOLDER,   shared_at + NG_PAD_OFFSET) != 1) return 0;
    return 1;
}

int viu_fsr3_region_ok(uint64_t at, uint64_t bytes, uint64_t want, uint64_t align,
                       uint64_t img_lo, uint64_t img_hi,
                       uint64_t blk_lo, uint64_t blk_hi) {
    if (!at || !bytes || bytes != want || !align || (align & (align - 1ull)) != 0ull)
        return 0;
    if ((at & (align - 1ull)) != 0ull || at + bytes < at)
        return 0;
    if (!(at + bytes <= img_lo || at >= img_hi))
        return 0;
    if (!(at + bytes <= blk_lo || at >= blk_hi))
        return 0;
    return 1;
}

/* Short: the Web UI's status line and the log show it */
const char *viu_fsr3_pack_why(uint32_t why) {
    switch (why) {
    case NG_PACK_NO_FILE:   return "no lsfg4.ngp when the game started";
    case NG_PACK_GPU_BLOCK: return "no room in GPU memory";
    case NG_PACK_TOO_LARGE: return "pack too large";
    case NG_PACK_READ:      return "pack could not be read";
    case NG_PACK_BAD:       return "pack damaged, make it again";
    case NG_PACK_FRAME:     return "pack is not for 3840x2160";
    case NG_PACK_FIT:       return "pack does not fit";
    case NG_PACK_CMD_ROOM:  return "command buffer full, retrying";
    case NG_PACK_MEM_FREE:  return "too little free memory";
    case NG_PACK_MEM_ALLOC:
    case NG_PACK_MEM_MAP:   return "memory refused";
    case NG_PACK_REACH:     return "pack out of shader reach";
    default:                return "unknown reason";
    }
}

void viu_fsr3_reset(void) {
    memset(&g_eng, 0, sizeof(g_eng));
    g_eng.state = VIU_FSR3_IDLE;
    g_eng.start_us = -1;
    ng_ui_reset();
}

void viu_fsr3_mark_dirty(const struct viu_config *cfg) {
    if (!cfg || g_eng.state == VIU_FSR3_IDLE || g_eng.state == VIU_FSR3_ERROR)
        return;
    g_eng.cfg_dirty = 1;
    if (g_eng.state == VIU_FSR3_RUNNING && cfg->fsr3_mode != g_eng.active_mode &&
        cfg->fsr3_mode <= 2u && g_eng.active_mode <= 2u) {
        g_eng.pending_mode = cfg->fsr3_mode;
        g_eng.mode_change_pending = 1;
    }
}

void viu_fsr3_get_telemetry(struct viu_fsr3_telemetry *out) {
    if (out)
        *out = g_eng.telem;
}

#ifdef HOST_TEST
int viu_fsr3_arm(uint32_t pid, long long start_us, uint64_t base,
                 const struct viu_game_target *t, const struct viu_config *cfg,
                 int is_pro, int pool_cut_ok) {
    (void)pid; (void)start_us; (void)base; (void)t; (void)cfg; (void)is_pro; (void)pool_cut_ok;
    return 0;
}
void viu_fsr3_tick(uint32_t pid, long long start_us, uint64_t base,
                   const struct viu_game_target *t, const struct viu_config *cfg,
                   int cpu_c, int soc_c, int *out_hz120_changed, int *out_hz120_val) {
    (void)pid; (void)start_us; (void)base; (void)t; (void)cfg; (void)cpu_c; (void)soc_c;
    if (out_hz120_changed) *out_hz120_changed = 0;
    if (out_hz120_val) *out_hz120_val = 0;
}
#else

static const struct ng_game k_gtavi_ui = {
    .name     = "Grand Theft Auto VI",
    .title_id = "PPSA01547",
    .version  = "01.002/01.003",
    .ui_mask  = { 0u, 0xffffff00u, ~0u, ~0u, ~0u, ~0u, ~0u, 0u },
    .ui_value = { 0u, 0xc3800000u, 0x021bc3bfu, 0x91b00facu, 0u, 0x00700000u, 0x006b0000u, 0u },
    .ui_meta  = 0x1fe0000u,
    .ui_bytes = 0x1fe0000u,
};

static const char *const k_kern_libs[]  = { "libkernel.sprx", "libkernel_sys.sprx", "libkernel_web.sprx", NULL };
static const char *const k_video_libs[] = { "libSceVideoOut.sprx", NULL };
static const char *const k_agc_libs[]   = { "libSceAgc.sprx", "libSceAgc.prx", NULL };
static const char *const k_pad_libs[]   = { "libScePad.sprx", NULL };

static uint64_t fnv1a_64(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    size_t i;
    for (i = 0; i < n; i++)
        h = (h ^ (uint64_t)p[i]) * 1099511628211ull;
    return h;
}

/* What really runs: the core puts MOTION in place of LSFG 4 without a pack */
static const char *running_name(int32_t generator) {
    if (generator == VIU_GEN_LSFG4 && access(VIU_PACK_PATH, R_OK) != 0)
        return "MOTION (no LSFG 4 pack)";
    return viu_generator_name((uint32_t)generator);
}

static int pack_stopped(uint32_t state) {
    return state == NG_PACK_REFUSED || state == NG_PACK_UNFIT;
}

/* The LSFG 4 pack's report lies in the core's own memory; struct ng_pace says where */
static void poll_pack(uint32_t pid, const struct ng_shared *s) {
    struct ng_pace pace;
    struct ng_pack_report r;
    uint64_t at;
    if (viu_mem_read(pid, g_eng.shared_at + NG_PACE_OFFSET, &pace, sizeof(pace)) != 0)
        return;
    at = ng_pace_report_at(&pace, s->region, s->region_bytes);
    if (!at || viu_mem_read(pid, at + offsetof(struct ng_pace_report, pack), &r, sizeof(r)) != 0)
        return;
    if (g_eng.cfg_sent.generator == VIU_GEN_LSFG4 &&
        (r.state != g_eng.telem.pack_state || r.why != g_eng.telem.pack_why)) {
        if (pack_stopped(r.state))
            viu_log("WARN", "lsfg4: not running, MOTION instead: %s (state=%u why=%u detail=%d)",
                    viu_fsr3_pack_why(r.why), r.state, r.why, r.detail);
        else if (r.state == NG_PACK_ON)
            viu_log("OK", "lsfg4: running (%ux%u pack, %u passes, %llu MB)", r.frame_w, r.frame_h,
                    r.passes, (unsigned long long)(r.images_bytes >> 20));
    }
    g_eng.telem.pack_state  = r.state;
    g_eng.telem.pack_why    = r.why;
    g_eng.telem.pack_frames = r.generated;
}

static void set_msg(const char *msg) {
    snprintf(g_eng.telem.status_msg, sizeof(g_eng.telem.status_msg), "%s", msg ? msg : "");
}

static void fail_eng(const char *msg) {
    int was_active = (g_eng.state == VIU_FSR3_WAIT_REG || g_eng.state == VIU_FSR3_WAIT_FLIP ||
                      g_eng.state == VIU_FSR3_WAIT_LOAD || g_eng.state == VIU_FSR3_RUNNING);
    g_eng.state = VIU_FSR3_ERROR;
    g_eng.telem.state = VIU_FSR3_ERROR;
    set_msg(msg);
    viu_log("WARN", "fsr3: %s", msg);
    if (was_active) {
        viu_notify("VI-unlock: %s\nPlease restart GTA VI once — if this keeps happening, report an issue with /data/vi-unlock/vi-unlock.log",
                   msg ? msg : "FSR 3.1 error");
    }
}

static int fence_ok(uint32_t pid) {
    uint64_t m = 0;
    if (!g_eng.fenced || !g_eng.shared_at)
        return 1;
    if (viu_mem_read(pid, g_eng.shared_at + NG_LAUNCH_OFFSET, &m, 8u) != 0)
        return 0;
    return m == NG_LAUNCH_MAGIC;
}

static int wr_shared(uint32_t pid, uint64_t va, const void *buf, size_t len) {
    if (!viu_proc_alive(pid, g_eng.start_us) || !viu_proc_verify_allproc(pid, g_eng.start_us) || !fence_ok(pid))
        return -1;
    return viu_mem_write_rw(pid, va, buf, len);
}

static int ui_rd_cb(pid_t pid, uint64_t va, void *buf, size_t n) {
    if (!viu_proc_alive((uint32_t)pid, g_eng.start_us))
        return -1;
    return viu_mem_read((uint32_t)pid, va, buf, n);
}

static int ui_wr_cb(pid_t pid, uint64_t va, const void *buf, size_t n) {
    return wr_shared((uint32_t)pid, va, buf, n);
}

static int stage_core_img(void) {
    char tmp[128];
    FILE *f;
    size_t w;

    mkdir(VIU_CORE_DIR, 0777);
    chmod(VIU_CORE_DIR, 0777);
    snprintf(tmp, sizeof(tmp), "%s.tmp", VIU_CORE_IMG_PATH);
    f = fopen(tmp, "wb");
    if (!f)
        return -1;
    w = fwrite(VIU_FSR3_CORE_IMG, 1u, VIU_FSR3_CORE_IMG_LEN, f);
    if (fclose(f) != 0 || w != VIU_FSR3_CORE_IMG_LEN) {
        unlink(tmp);
        return -1;
    }
    chmod(tmp, 0666);
    if (rename(tmp, VIU_CORE_IMG_PATH) != 0) {
        unlink(tmp);
        return -1;
    }
    chmod(VIU_CORE_IMG_PATH, 0666);
    return 0;
}

static int hook_got64(uint32_t pid, uint64_t slot_va, uint64_t orig_fn, uint64_t hook_va) {
    uint64_t rb = 0;
    if (viu_mem_write_code(pid, slot_va, &hook_va, 8u) == 0 &&
        viu_mem_read(pid, slot_va, &rb, 8u) == 0 && rb == hook_va)
        return 1;
    viu_mem_write_code(pid, slot_va, &orig_fn, 8u);
    return 0;
}

static uint64_t scan_got(uint32_t pid, uint64_t base, const struct viu_game_target *t,
                         uint64_t target_fn, uint64_t hook_va, int *already) {
    uint64_t page[512];
    uint32_t rva;
    if (already) *already = 0;
    for (rva = t->got_lo_rva; rva < t->got_hi_rva; rva += (uint32_t)sizeof(page)) {
        uint32_t chunk = (t->got_hi_rva - rva < (uint32_t)sizeof(page))
                         ? (t->got_hi_rva - rva) : (uint32_t)sizeof(page);
        uint32_t i, n = chunk / 8u;
        if (viu_mem_read(pid, base + rva, page, chunk) != 0)
            continue;
        for (i = 0; i < n; i++) {
            if (hook_va && page[i] == hook_va) {
                if (already) *already = 1;
                return base + rva + (uint64_t)i * 8u;
            }
            if (page[i] == target_fn)
                return base + rva + (uint64_t)i * 8u;
        }
    }
    return 0ull;
}

static int pick_upscaler(uint32_t pid, uint64_t base, const struct viu_game_target *t,
                         int *out_is_pssr, uint64_t *out_slot, uint64_t *out_orig) {
    uint64_t obj = 0, tbl = 0, slot13 = 0, cur = 0;
    /* PS5 Pro: inspect live active upscaler object */
    if (g_eng.is_pro && t->upscaler_active_rva) {
        if (viu_mem_read(pid, base + t->upscaler_active_rva, &obj, 8u) == 0 &&
            obj > base && viu_mem_read(pid, obj, &tbl, 8u) == 0 && tbl > base) {
            slot13 = tbl + 13ull * 8ull;
            if (viu_mem_read(pid, slot13, &cur, 8u) == 0) {
                if (cur == base + t->pssr_exec_rva) {
                    *out_is_pssr = 1; *out_slot = slot13; *out_orig = cur; return 1;
                }
                if (cur == base + t->taa2u_exec_rva) {
                    *out_is_pssr = 0; *out_slot = slot13; *out_orig = cur; return 1;
                }
            }
        }
    }
    /* Base PS5 (or Pro fallback): hook TAA2U::Execute vtable slot 13 */
    if (t->taa2u_vtable_rva && t->taa2u_exec_rva) {
        uint64_t slot = base + t->taa2u_vtable_rva;
        if (viu_mem_read(pid, slot, &cur, 8u) == 0 && cur == base + t->taa2u_exec_rva) {
            *out_is_pssr = 0; *out_slot = slot; *out_orig = cur; return 1;
        }
    }
    if (g_eng.is_pro && t->pssr_vtable_rva && t->pssr_exec_rva) {
        uint64_t slot = base + t->pssr_vtable_rva;
        if (viu_mem_read(pid, slot, &cur, 8u) == 0 && cur == base + t->pssr_exec_rva) {
            *out_is_pssr = 1; *out_slot = slot; *out_orig = cur; return 1;
        }
    }
    return 0;
}

static int write_stub_at(uint32_t pid, uint64_t va, const uint8_t *stub, size_t len,
                         uint64_t pat, uint64_t shared_val) {
    uint8_t buf[2048];
    uint8_t verify[2048];
    size_t slot = (len + 0x3fu) & ~0x3fu;
    if (!stub || len == 0u || slot > sizeof(buf))
        return 0;
    memset(buf, 0xcc, slot);
    memcpy(buf, stub, len);
    if (patch_placeholder(buf, len, pat, shared_val) != 1)
        return 0;
    if (viu_mem_write_code(pid, va, buf, slot) != 0 ||
        viu_mem_read(pid, va, verify, slot) != 0 ||
        memcmp(verify, buf, slot) != 0)
        return 0;
    return 1;
}

int viu_fsr3_arm(uint32_t pid, long long start_us, uint64_t base,
                 const struct viu_game_target *t, const struct viu_config *cfg,
                 int is_pro, int pool_cut_ok) {
    uint8_t bundle[VIU_BUNDLE_SIZE], verify_b[VIU_BUNDLE_SIZE];
    struct ng_launch l;
    struct viu_cave_map cmap;
    uint64_t shared_at = base + t->shared_page_rva;
    uint64_t launch_at = shared_at + NG_LAUNCH_OFFSET;
    uint64_t cave_va = 0, cur_reg = 0, fn_reg = 0;
    int split_caves = 0;
    unsigned tries;

    viu_fsr3_reset();
    g_eng.pid             = pid;
    g_eng.start_us        = start_us;
    g_eng.base            = base;
    g_eng.shared_at       = shared_at;
    g_eng.is_pro          = is_pro ? 1 : 0;
    g_eng.active_mode     = (cfg && cfg->fsr3_mode <= 3u) ? cfg->fsr3_mode : 0u;
    g_eng.telem.mode      = g_eng.active_mode;
    g_eng.telem.generator = (cfg && cfg->fsr3_generator <= VIU_GEN_LSFG4) ? cfg->fsr3_generator : VIU_GEN_FSR3;

    /* Wait for rtld to populate sceVideoOutRegisterBuffers2 GOT slot before holding */
    for (tries = 0; tries < 200u; tries++) {
        if (!viu_proc_alive(pid, start_us)) {
            fail_eng("Game exited while waiting for rtld");
            return 0;
        }
        if (viu_mem_read(pid, base + t->reg_bufs2_got_rva, &cur_reg, 8u) == 0 &&
            cur_reg >= 0x100000000ull)
            break;
        usleep(10000);
    }
    if (cur_reg < 0x100000000ull) {
        fail_eng("Timed out waiting for rtld RegisterBuffers2 GOT");
        return 0;
    }

    if (!viu_proc_hold(pid, start_us)) {
        fail_eng("Could not acquire all-thread SSTOP hold");
        return 0;
    }

    /* Check re-attach to an already-running VI-unlock / FSR 3.1 session */
    {
        struct ng_launch ex;
        struct ng_shared sh;
        if (viu_mem_read(pid, launch_at, &ex, sizeof(ex)) == 0 && ex.magic == NG_LAUNCH_MAGIC) {
            struct viu_cave_map ex_map;
            if (viu_mem_read(pid, shared_at + VIU_CAVE_MAP_OFFSET, &ex_map, sizeof(ex_map)) == 0 &&
                ex_map.magic == VIU_CAVE_MAP_MAGIC) {
                g_eng.cave_va      = ex_map.regstub_va;
                g_eng.regstub_va   = ex_map.regstub_va;
                g_eng.stub_va      = ex_map.stub_va;
                g_eng.applystub_va = ex_map.applystub_va;
                g_eng.padstub_va   = ex_map.padstub_va;
            } else if (viu_mem_read(pid, base + t->reg_bufs2_got_rva, &cur_reg, 8u) == 0) {
                g_eng.cave_va      = cur_reg - VIU_OFF_REGSTUB;
                g_eng.regstub_va   = g_eng.cave_va + VIU_OFF_REGSTUB;
                g_eng.stub_va      = g_eng.cave_va + VIU_OFF_STUB;
                g_eng.applystub_va = g_eng.cave_va + VIU_OFF_APPLYSTUB;
                g_eng.padstub_va   = g_eng.cave_va + VIU_OFF_PADSTUB;
            }
            g_eng.fenced = 1;
            g_eng.hz120_granted = (ng_launch_120hz(&ex) == 1) ? 1 : 0;
            g_eng.telem.hz120_granted = (uint32_t)g_eng.hz120_granted;
            viu_proc_resume(pid);
            if (viu_mem_read(pid, shared_at, &sh, sizeof(sh)) == 0 &&
                sh.magic == NG_SHARED_MAGIC && sh.state == NG_ST_RUNNING) {
                const char *gen_name = viu_generator_name((uint32_t)sh.cfg.generator);
                g_eng.state = VIU_FSR3_RUNNING;
                g_eng.telem.state = VIU_FSR3_RUNNING;
                g_eng.telem.generator = (uint32_t)sh.cfg.generator;
                memcpy(&g_eng.cfg_sent, (const void *)&sh.cfg, sizeof(g_eng.cfg_sent));
                if (cfg)
                    viu_fsr3_mark_dirty(cfg);
                g_eng.ui_on = 1;
                snprintf(g_eng.telem.status_msg, sizeof(g_eng.telem.status_msg),
                         "Re-attached to active %s", gen_name);
                viu_log("OK", "fsr3: re-attached to running %s session", gen_name);
                return 1;
            }
            if (ex.expanded) {
                g_eng.state = VIU_FSR3_WAIT_FLIP;
                g_eng.telem.state = VIU_FSR3_WAIT_FLIP;
                g_eng.state_t0_ms = viu_uptime_ms();
                set_msg("Re-attached; waiting for 3D render");
                return 1;
            }
        }
    }

    fn_reg = viu_sym_resolve_held(pid, start_us, k_video_libs, "sceVideoOutRegisterBuffers2", NULL);
    if (!fn_reg) {
        viu_proc_resume(pid);
        fail_eng("sceVideoOutRegisterBuffers2 symbol not found");
        return 0;
    }
    if (viu_mem_read(pid, base + t->reg_bufs2_got_rva, &cur_reg, 8u) != 0 || cur_reg != fn_reg) {
        viu_proc_resume(pid);
        fail_eng("RegisterBuffers2 GOT already hooked by another payload");
        return 0;
    }

    if (!viu_fsr3_build_bundle(bundle, shared_at,
                               VIU_FSR3_REGSTUB_BIN,   VIU_FSR3_REGSTUB_BIN_LEN,
                               VIU_FSR3_STUB_BIN,      VIU_FSR3_STUB_BIN_LEN,
                               VIU_FSR3_APPLYSTUB_BIN, VIU_FSR3_APPLYSTUB_BIN_LEN,
                               VIU_FSR3_PADSTUB_BIN,   VIU_FSR3_PADSTUB_BIN_LEN)) {
        viu_proc_resume(pid);
        fail_eng("Failed building FSR 3.1 stub bundle");
        return 0;
    }

    memset(&cmap, 0, sizeof(cmap));
    cmap.magic = VIU_CAVE_MAP_MAGIC;
    if (viu_vma_find_prx_cave(pid, sizeof(bundle), &cave_va)) {
        cmap.regstub_va   = cave_va + VIU_OFF_REGSTUB;
        cmap.stub_va      = cave_va + VIU_OFF_STUB;
        cmap.applystub_va = cave_va + VIU_OFF_APPLYSTUB;
        cmap.padstub_va   = cave_va + VIU_OFF_PADSTUB;
    } else {
        struct viu_cave_span used[4];
        static const size_t k_sizes[4] = {
            VIU_OFF_STUB - VIU_OFF_REGSTUB,
            VIU_OFF_APPLYSTUB - VIU_OFF_STUB,
            VIU_OFF_PADSTUB - VIU_OFF_APPLYSTUB,
            VIU_BUNDLE_SIZE - VIU_OFF_PADSTUB,
        };
        uint64_t *ptrs[4] = {
            &cmap.regstub_va, &cmap.stub_va, &cmap.applystub_va, &cmap.padstub_va
        };
        size_t s_idx;
        split_caves = 1;
        for (s_idx = 0; s_idx < 4u; s_idx++) {
            if (!viu_vma_find_exec_cave_ex(pid, k_sizes[s_idx], used, s_idx, ptrs[s_idx])) {
                viu_vma_dump_exec(pid);
                viu_proc_resume(pid);
                fail_eng("No PRX exec cave found (4352 B)");
                return 0;
            }
            used[s_idx].start = *ptrs[s_idx];
            used[s_idx].end   = *ptrs[s_idx] + k_sizes[s_idx];
        }
        cave_va = cmap.regstub_va;
    }

    memset(&l, 0, sizeof(l));
    l.magic               = NG_LAUNCH_MAGIC;
    l.fn_register         = fn_reg;
    l.fn_alloc_direct     = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelAllocateDirectMemory", NULL);
    l.fn_map_direct       = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelMapDirectMemory", NULL);
    l.fn_munmap           = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelMunmap", NULL);
    l.fn_release_direct   = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelReleaseDirectMemory", NULL);
    l.fn_output_supported = viu_sym_resolve_held(pid, start_us, k_video_libs, "sceVideoOutIsOutputSupported", NULL);
    l.fn_configure_output = viu_sym_resolve_held(pid, start_us, k_video_libs, "sceVideoOutConfigureOutput", NULL);
    l.direct_end          = (uint64_t)sceKernelGetDirectMemorySize();
    l.block_bytes         = VIU_DISPLAY_BYTES;
    l.blocks_want         = pool_cut_ok ? NG_LAUNCH_BLOCKS : 0u;
    l.display_want        = NG_LAUNCH_SHOWN;
    l.hz_want             = (cfg && ng_mode_asks_120hz((int)cfg->fsr3_mode)) ? 1u : 0u;
    l.menu_bytes          = 0ull;

    if (!l.fn_alloc_direct || !l.fn_map_direct || !l.fn_munmap || !l.fn_release_direct) {
        viu_proc_resume(pid);
        fail_eng("libkernel direct-memory symbols unavailable");
        return 0;
    }
    if (stage_core_img() != 0) {
        viu_proc_resume(pid);
        fail_eng("Failed staging core.img");
        return 0;
    }
    if (access(VIU_PACK_PATH, R_OK) == 0)
        viu_log("INFO", "lsfg4: pack found (%s)", VIU_PACK_PATH);
    else if (g_eng.telem.generator == VIU_GEN_LSFG4)
        viu_notify("VI-unlock: LSFG 4 needs your own pack at %s before GTA VI starts. MOTION runs instead.", VIU_PACK_PATH);
    g_eng.image_sum = fnv1a_64(VIU_FSR3_CORE_IMG, VIU_FSR3_CORE_IMG_LEN);

    int code_ok = 0;
    if (!split_caves) {
        code_ok = (viu_mem_write_code(pid, cave_va, bundle, sizeof(bundle)) == 0 &&
                   viu_mem_read(pid, cave_va, verify_b, sizeof(verify_b)) == 0 &&
                   memcmp(verify_b, bundle, sizeof(bundle)) == 0);
    } else {
        code_ok = (write_stub_at(pid, cmap.regstub_va,   VIU_FSR3_REGSTUB_BIN,   VIU_FSR3_REGSTUB_BIN_LEN,
                                 NG_REGSTUB_PLACEHOLDER,   shared_at + NG_LAUNCH_OFFSET) &&
                   write_stub_at(pid, cmap.stub_va,      VIU_FSR3_STUB_BIN,      VIU_FSR3_STUB_BIN_LEN,
                                 NG_STUB_PLACEHOLDER,      shared_at) &&
                   write_stub_at(pid, cmap.applystub_va, VIU_FSR3_APPLYSTUB_BIN, VIU_FSR3_APPLYSTUB_BIN_LEN,
                                 NG_APPLYSTUB_PLACEHOLDER, shared_at + NG_APPLY_OFFSET) &&
                   write_stub_at(pid, cmap.padstub_va,   VIU_FSR3_PADSTUB_BIN,   VIU_FSR3_PADSTUB_BIN_LEN,
                                 NG_PADSTUB_PLACEHOLDER,   shared_at + NG_PAD_OFFSET));
    }

    if (wr_shared(pid, launch_at, &l, sizeof(l)) != 0 ||
        wr_shared(pid, shared_at + VIU_CAVE_MAP_OFFSET, &cmap, sizeof(cmap)) != 0 ||
        !code_ok ||
        !hook_got64(pid, base + t->reg_bufs2_got_rva, fn_reg, cmap.regstub_va)) {
        viu_proc_resume(pid);
        fail_eng("Failed installing FSR 3.1 launch hooks");
        return 0;
    }

    viu_proc_resume(pid);

    g_eng.cave_va      = cave_va;
    g_eng.regstub_va   = cmap.regstub_va;
    g_eng.stub_va      = cmap.stub_va;
    g_eng.applystub_va = cmap.applystub_va;
    g_eng.padstub_va   = cmap.padstub_va;
    g_eng.fenced      = 1;
    g_eng.state       = VIU_FSR3_WAIT_REG;
    g_eng.telem.state = VIU_FSR3_WAIT_REG;
    g_eng.state_t0_ms = viu_uptime_ms();
    {
        const char *gen_name = viu_generator_name(g_eng.telem.generator);
        char msg[96];
        snprintf(msg, sizeof(msg), "%s armed; waiting for display", gen_name);
        set_msg(msg);
        viu_log("OK", "fsr3: launch armed (gen=%s profile=%s shared=0x%llx cave=0x%llx pool_cut=%d hz_want=%u)",
                gen_name, t->version_name, (unsigned long long)shared_at, (unsigned long long)cave_va,
                pool_cut_ok, l.hz_want);
    }
    return 1;
}

static int install_core_hooks(uint32_t pid, long long start_us, uint64_t base,
                              const struct viu_game_target *t, const struct viu_config *cfg) {
    const struct ng_core_head *head = (const struct ng_core_head *)VIU_FSR3_CORE_IMG;
    struct ng_shared s;
    struct ng_pace pace;
    struct ng_text txt;
    struct ng_apply app;
    struct ng_pad pad;
    uint64_t fn_flip = 0, flip_slot = 0, cur_flip = 0;
    uint64_t fn_pad = 0, pad_slot = 0, cur_pad = 0;
    uint64_t apply_slot = 0, apply_orig = 0;
    int flip_alr = 0, pad_alr = 0, is_pssr = 0;

    if (head->magic != NG_CORE_MAGIC) {
        fail_eng("Invalid FSR 3.1 core header");
        return -1;
    }
    if (!viu_proc_hold(pid, start_us))
        return 0;

    fn_flip = viu_sym_resolve_held(pid, start_us, k_agc_libs, "sceAgcDcbSetFlip", NULL);
    if (!fn_flip)
        fn_flip = viu_sym_resolve_held(pid, start_us, k_agc_libs, "sceAgcAcbSetFlip", NULL);
    if (!fn_flip) {
        viu_proc_resume(pid);
        return 0;
    }

    if (viu_mem_read(pid, base + t->flip_got_rva, &cur_flip, 8u) == 0 &&
        (cur_flip == fn_flip || cur_flip == g_eng.stub_va)) {
        flip_slot = base + t->flip_got_rva;
        flip_alr  = (cur_flip == g_eng.stub_va);
    } else {
        flip_slot = scan_got(pid, base, t, fn_flip, g_eng.stub_va, &flip_alr);
    }
    if (!flip_slot) {
        viu_proc_resume(pid);
        return 0;
    }

    memset(&s, 0, sizeof(s));
    memset(&pace, 0, sizeof(pace));
    memset(&txt, 0, sizeof(txt));
    memset(&app, 0, sizeof(app));
    memset(&pad, 0, sizeof(pad));

    s.magic             = NG_SHARED_MAGIC;
    s.abi               = NG_ABI_VERSION;
    s.state             = NG_ST_ARMED;
    s.fn_flip           = fn_flip;
    s.fn_alloc_direct   = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelAllocateDirectMemory", NULL);
    s.fn_map_direct     = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelMapDirectMemory", NULL);
    s.fn_avail_direct   = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelAvailableDirectMemorySize", NULL);
    s.fn_munmap         = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelMunmap", NULL);
    s.fn_release_direct = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelReleaseDirectMemory", NULL);
    s.fn_open           = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "open", NULL);
    s.fn_read           = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "read", NULL);
    s.fn_close          = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "close", NULL);
    s.fn_usleep         = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "sceKernelUsleep", NULL);
    s.fn_cb_nop         = viu_sym_resolve_held(pid, start_us, k_agc_libs,   "sceAgcCbNop", "LtTouSCZjHM");
    s.fn_flip_status    = viu_sym_resolve_held(pid, start_us, k_video_libs, "sceVideoOutGetFlipStatus", NULL);
    s.fn_set_flip_rate  = viu_sym_resolve_held(pid, start_us, k_video_libs, "sceVideoOutSetFlipRate", NULL);
    s.fn_wait_vblank    = viu_sym_resolve_held(pid, start_us, k_video_libs, "sceVideoOutWaitVblank", NULL);

    if (!s.fn_alloc_direct || !s.fn_map_direct || !s.fn_munmap || !s.fn_release_direct ||
        !s.fn_open || !s.fn_read || !s.fn_close || !s.fn_cb_nop || !s.fn_wait_vblank) {
        viu_proc_resume(pid);
        fail_eng("Required PS5 libkernel/AGC/VideoOut symbols missing");
        return -1;
    }

    s.launch_at      = g_eng.shared_at + NG_LAUNCH_OFFSET;
    s.stay           = 1u;
    s.tsc_hz         = sceKernelGetTscFrequency();
    viu_fsr3_fill_cfg((struct ng_cfg *)&s.cfg, cfg);
    s.cfg_set        = 1u;
    s.run_mode       = (int32_t)g_eng.active_mode;
    s.run_force      = 1;
    s.direct_end     = (uint64_t)sceKernelGetDirectMemorySize();
    s.region_bytes   = (head->memory_bytes + 0x1ffffull) & ~0x1ffffull;
    s.image_bytes    = head->image_bytes;
    s.entry_offset   = head->entry_offset;
    s.hdr_test       = NG_HDR_TEST_NONE;
    s.step_at        = base + t->target_frame_sec_rva;
    s.step_stock     = VIU_STOCK_STEP_BITS;
    s.rate_own_at    = base + t->app_framelock_rva;
    snprintf(s.image_path, sizeof(s.image_path), "%s", VIU_CORE_IMG_PATH);

    g_eng.region_bytes = s.region_bytes;
    memcpy(&g_eng.cfg_sent, (const void *)&s.cfg, sizeof(g_eng.cfg_sent));

    pace.magic            = NG_PACE_MAGIC;
    pace.fn_submit_flip   = viu_sym_resolve_held(pid, start_us, k_video_libs, "sceVideoOutSubmitFlip", NULL);
    pace.fn_thread_create = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "scePthreadCreate", NULL);
    pace.fn_thread_join   = viu_sym_resolve_held(pid, start_us, k_kern_libs,  "scePthreadJoin", NULL);

    txt.magic = NG_TEXT_MAGIC;
    snprintf(txt.version, sizeof(txt.version), "v%s", VIU_VERSION);

    wr_shared(pid, g_eng.shared_at + NG_TEXT_OFFSET, &txt, sizeof(txt));
    wr_shared(pid, g_eng.shared_at + NG_PACE_OFFSET, &pace, sizeof(pace));

    if (pick_upscaler(pid, base, t, &is_pssr, &apply_slot, &apply_orig)) {
        app.magic       = NG_APPLY_MAGIC;
        app.fn_original = apply_orig;
        if (!is_pssr && t->taa2u_obj_rva) {
            app.fov_object = base + t->taa2u_obj_rva;
            app.fov_last   = 0xa0u;
        }
        if (wr_shared(pid, g_eng.shared_at + NG_APPLY_OFFSET, &app, sizeof(app)) == 0 &&
            hook_got64(pid, apply_slot, apply_orig, g_eng.applystub_va)) {
            g_eng.apply_hooked  = 1;
            g_eng.apply_is_pssr = is_pssr;
            g_eng.apply_slot_va = apply_slot;
            g_eng.apply_orig    = apply_orig;
            g_eng.ui_on         = ng_ui_begin(&k_gtavi_ui, (pid_t)pid,
                                              g_eng.shared_at + NG_UI_OFFSET, ui_wr_cb);
            viu_log("OK", "fsr3: hooked %s::Execute vtable 0x%llx",
                    is_pssr ? "PSSR" : "TAA2U", (unsigned long long)apply_slot);
        }
    }

    fn_pad = viu_sym_resolve_held(pid, start_us, k_pad_libs, "scePadReadState", "YndgXqQVV7c");
    if (fn_pad) {
        if (viu_mem_read(pid, base + t->pad_got_rva, &cur_pad, 8u) == 0 &&
            (cur_pad == fn_pad || cur_pad == g_eng.padstub_va)) {
            pad_slot = base + t->pad_got_rva;
            pad_alr  = (cur_pad == g_eng.padstub_va);
        } else {
            pad_slot = scan_got(pid, base, t, fn_pad, g_eng.padstub_va, &pad_alr);
        }
        if (pad_slot) {
            pad.magic       = NG_PAD_MAGIC;
            pad.fn_original = fn_pad;
            if (wr_shared(pid, g_eng.shared_at + NG_PAD_OFFSET, &pad, sizeof(pad)) == 0 &&
                (pad_alr || hook_got64(pid, pad_slot, fn_pad, g_eng.padstub_va))) {
                g_eng.pad_hooked  = 1;
                g_eng.pad_slot_va = pad_slot;
                g_eng.pad_orig    = fn_pad;
                viu_log("OK", "fsr3: hooked scePadReadState GOT 0x%llx (Anti-Lag ready)",
                        (unsigned long long)pad_slot);
            }
        }
    }

    if (wr_shared(pid, g_eng.shared_at, &s, sizeof(s)) != 0 ||
        (!flip_alr && !hook_got64(pid, flip_slot, fn_flip, g_eng.stub_va))) {
        viu_proc_resume(pid);
        fail_eng("Failed committing sceAgcDcbSetFlip GOT hook");
        return -1;
    }

    g_eng.flip_slot_va = flip_slot;
    g_eng.flip_orig    = fn_flip;
    viu_proc_resume(pid);

    g_eng.state       = VIU_FSR3_WAIT_LOAD;
    g_eng.telem.state = VIU_FSR3_WAIT_LOAD;
    g_eng.state_t0_ms = viu_uptime_ms();
    {
        char msg[96];
        snprintf(msg, sizeof(msg), "Loading %s GPU core", viu_generator_name(g_eng.telem.generator));
        set_msg(msg);
    }
    viu_log("OK", "fsr3: hooked sceAgcDcbSetFlip GOT 0x%llx; waiting for core load",
            (unsigned long long)flip_slot);
    return 1;
}

void viu_fsr3_tick(uint32_t pid, long long start_us, uint64_t base,
                   const struct viu_game_target *t, const struct viu_config *cfg,
                   int cpu_c, int soc_c, int *out_hz120_changed, int *out_hz120_val) {
    unsigned long now = viu_uptime_ms();

    if (out_hz120_changed) *out_hz120_changed = 0;
    if (out_hz120_val)     *out_hz120_val     = 0;

    if (g_eng.state == VIU_FSR3_IDLE || g_eng.state == VIU_FSR3_ERROR)
        return;
    if (!viu_proc_alive(pid, start_us)) {
        viu_fsr3_reset();
        return;
    }

    if (g_eng.state == VIU_FSR3_WAIT_REG) {
        struct ng_launch l;
        if (now - g_eng.last_poll_ms < 200ul)
            return;
        g_eng.last_poll_ms = now;
        if (viu_mem_read(pid, g_eng.shared_at + NG_LAUNCH_OFFSET, &l, sizeof(l)) != 0)
            return;
        if (l.calls > 0u) {
            int hz = ng_launch_120hz(&l);
            g_eng.hz120_granted = (hz == 1) ? 1 : 0;
            g_eng.telem.hz120_granted = (uint32_t)g_eng.hz120_granted;
            if (!g_eng.hz120_notified) {
                g_eng.hz120_notified = 1;
                if (out_hz120_changed) *out_hz120_changed = 1;
                if (out_hz120_val)     *out_hz120_val     = g_eng.hz120_granted;
            }
            viu_log("OK", "fsr3: display registered (calls=%u blocks=%u expanded=%u hz120=%d)",
                    l.calls, l.blocks, l.expanded, g_eng.hz120_granted);
            g_eng.state       = VIU_FSR3_WAIT_FLIP;
            g_eng.telem.state = VIU_FSR3_WAIT_FLIP;
            g_eng.state_t0_ms = now;
            set_msg("Display ready; hooking render");
        }
        return;
    }

    if (g_eng.state == VIU_FSR3_WAIT_FLIP) {
        if (now - g_eng.state_t0_ms < 2000ul || now - g_eng.last_poll_ms < 300ul)
            return;
        g_eng.last_poll_ms = now;
        install_core_hooks(pid, start_us, base, t, cfg);
        return;
    }

    if (g_eng.state == VIU_FSR3_WAIT_LOAD) {
        struct ng_shared s;
        if (now - g_eng.last_poll_ms < 100ul)
            return;
        g_eng.last_poll_ms = now;
        if (viu_mem_read(pid, g_eng.shared_at, &s, sizeof(s)) != 0)
            return;
        if (s.state == NG_ST_FAILED) {
            char msg[96];
            snprintf(msg, sizeof(msg), "FSR 3.1 load failed (code=%u; ShadowMountPlus needed?)", s.fail);
            fail_eng(msg);
            return;
        }
        if (s.state == NG_ST_LOADED && s.region != 0ull) {
            uint8_t *check;
            if (!viu_fsr3_region_ok(s.region, s.region_bytes, g_eng.region_bytes, 0x20000ull,
                                    base, base + t->image_end_rva,
                                    g_eng.shared_at, g_eng.shared_at + 0x1000ull)) {
                fail_eng("Refused unsafe core region");
                return;
            }
            check = (uint8_t *)malloc(VIU_FSR3_CORE_IMG_LEN);
            if (!check || viu_mem_read(pid, s.region, check, VIU_FSR3_CORE_IMG_LEN) != 0 ||
                fnv1a_64(check, VIU_FSR3_CORE_IMG_LEN) != g_eng.image_sum) {
                free(check);
                fail_eng("FSR 3.1 core checksum mismatch");
                return;
            }
            free(check);

            if (!viu_proc_hold(pid, start_us))
                return;
            int mrc = viu_mprotect_rwx_held(pid, start_us, s.region, (size_t)s.region_bytes);
            if (mrc != 0) {
                viu_proc_resume(pid);
                char msg[96];
                snprintf(msg, sizeof(msg), "Safe mprotect check failed (rc=%d)", mrc);
                fail_eng(msg);
                return;
            }
            uint32_t go_val = 1u;
            wr_shared(pid, g_eng.shared_at + offsetof(struct ng_shared, go), &go_val, 4u);
            viu_proc_resume(pid);

            g_eng.state           = VIU_FSR3_RUNNING;
            g_eng.telem.state     = VIU_FSR3_RUNNING;
            g_eng.telem.generator = (uint32_t)g_eng.cfg_sent.generator;
            g_eng.state_t0_ms     = now;
            {
                const char *gen_name = running_name(g_eng.cfg_sent.generator);
                char msg[96];
                snprintf(msg, sizeof(msg), "%s Active", gen_name);
                set_msg(msg);
                viu_log("OK", "fsr3: core executable at 0x%llx (%llu B, prot 0x3->0x7); %s live!",
                        (unsigned long long)s.region, (unsigned long long)s.region_bytes, gen_name);
                viu_notify("VI-unlock v%s: %s Frame Gen Active!", VIU_VERSION, gen_name);
            }
        }
        return;
    }

    /* RUNNING state */
    if (g_eng.ui_on && now - g_eng.last_ui_ms >= 200ul) {
        struct ng_ui u;
        g_eng.last_ui_ms = now;
        memset(&u, 0, sizeof(u));
        ng_ui_poll(&k_gtavi_ui, (pid_t)pid, g_eng.shared_at + NG_UI_OFFSET,
                   ui_rd_cb, ui_wr_cb, VIU_UI_MEM_PATH, &u);
        g_eng.telem.ui_masks_on = u.on ? 1u : 0u;
    }

    if (g_eng.cfg_dirty && cfg) {
        struct ng_cfg next;
        viu_fsr3_fill_cfg(&next, cfg);
        if (memcmp(&next, &g_eng.cfg_sent, sizeof(next)) != 0) {
            if (wr_shared(pid, g_eng.shared_at + offsetof(struct ng_shared, cfg),
                          &next, sizeof(next)) == 0) {
                int gen_changed = (next.generator != g_eng.cfg_sent.generator);
                g_eng.cfg_sent = next;
                g_eng.telem.generator = (uint32_t)next.generator;
                g_eng.cfg_dirty = 0;
                if (gen_changed) {
                    const char *gen_name = running_name(next.generator);
                    char msg[96];
                    snprintf(msg, sizeof(msg), "%s Active", gen_name);
                    set_msg(msg);
                    viu_log("OK", "fsr3: live generator switched -> %s", gen_name);
                }
                viu_log("INFO", "fsr3: live config pushed (en=%d gen=%d mode=%d ag=%u ui=%d al=%d sharp=%d col=%d ovl=%d)",
                        next.enabled, next.generator, next.mode, cfg->fsr3_anti_ghost,
                        next.ui_masks, next.anti_lag, next.sharpen, next.color, next.fps_counter);
            }
        } else {
            g_eng.cfg_dirty = 0;
        }
    }

    if (now - g_eng.last_poll_ms < 500ul)
        return;
    g_eng.last_poll_ms = now;

    {
        struct ng_shared s;
        struct ng_apply app;
        if (viu_mem_read(pid, g_eng.shared_at, &s, sizeof(s)) != 0)
            return;

        g_eng.telem.generator   = (uint32_t)g_eng.cfg_sent.generator;
        g_eng.telem.mode        = (s.mode_live > 0u) ? (s.mode_live - 1u) : g_eng.active_mode;
        g_eng.telem.game_fps    = s.fps[0];
        g_eng.telem.gen_fps     = s.fps[1];
        g_eng.telem.shown_fps   = s.fps[2];
        g_eng.telem.hdr_on      = s.hdr_on;
        g_eng.telem.fsr3_frames = s.fsr3_generated;
        g_eng.telem.warp_frames = s.warp_frames;
        g_eng.telem.mix_frames  = s.mix_frames;
        g_eng.telem.fsr3_state  = s.fsr3_state;
        g_eng.telem.fail_code   = s.fail;
        poll_pack(pid, &s);

        if (s.state == NG_ST_FAILED) {
            char msg[96];
            snprintf(msg, sizeof(msg), "FSR 3.1 stopped (fail=%u)", s.fail);
            fail_eng(msg);
            return;
        }

        if (g_eng.apply_hooked &&
            viu_mem_read(pid, g_eng.shared_at + NG_APPLY_OFFSET, &app, sizeof(app)) == 0) {
            g_eng.telem.upscaler_calls = app.calls;
        }

        if (now - g_eng.last_log_ms >= 5000ul) {
            g_eng.last_log_ms = now;
            viu_log("INFO", "fsr3: live [%s] (%u -> %u FPS, +%u gen, fsr3=%u, warp=%u, mix=%u, lsfg4=%u, ui=%u, hdr=%u, upscaler=%u)",
                    viu_generator_name((uint32_t)g_eng.cfg_sent.generator),
                    s.fps[0], s.fps[2], s.fps[1], s.fsr3_generated, s.warp_frames, s.mix_frames,
                    g_eng.telem.pack_frames,
                    g_eng.telem.ui_masks_on, s.hdr_on, g_eng.telem.upscaler_calls);
        }

        if (g_eng.mode_change_pending && s.change_done == g_eng.mode_change_seq) {
            uint32_t new_seq = g_eng.mode_change_seq + 1u;
            int32_t target_m = (int32_t)g_eng.pending_mode;
            uint32_t want_120 = ng_mode_asks_120hz(target_m) ? 1u : 0u;
            wr_shared(pid, g_eng.shared_at + offsetof(struct ng_shared, change_mode), &target_m, 4u);
            wr_shared(pid, g_eng.shared_at + offsetof(struct ng_shared, change_hz), &want_120, 4u);
            wr_shared(pid, g_eng.shared_at + offsetof(struct ng_shared, change_seq), &new_seq, 4u);
            g_eng.mode_change_seq = new_seq;
            g_eng.active_mode = g_eng.pending_mode;
            g_eng.mode_change_pending = 0;
            viu_log("OK", "fsr3: live mode switched -> %u", g_eng.active_mode);
        }

        if (now - g_eng.last_stats_ms >= 2000ul && (cpu_c > 0 || soc_c > 0)) {
            struct ng_stats st;
            g_eng.last_stats_ms = now;
            memset(&st, 0, sizeof(st));
            st.seq     = ++g_eng.stats_seq;
            st.cpu_c   = (cpu_c > 0) ? cpu_c : -1;
            st.soc_c   = (soc_c > 0) ? soc_c : -1;
            st.fan_pct = -1;
            st.cpu_pct = -1;
            st.gpu_mhz = -1;
            st.power_w = -1;
            wr_shared(pid, g_eng.shared_at + NG_TEXT_OFFSET + offsetof(struct ng_text, stats),
                      &st, sizeof(st));
        }

        if (s.fps[2] > 0u) {
            char msg[96];
            const char *gen_name = !g_eng.cfg_sent.enabled ? "FG Off"
                                 : viu_generator_name((uint32_t)g_eng.cfg_sent.generator);
            if (g_eng.cfg_sent.enabled && g_eng.cfg_sent.generator == VIU_GEN_LSFG4 && pack_stopped(g_eng.telem.pack_state))
                snprintf(msg, sizeof(msg), "MOTION: %u -> %u FPS (LSFG 4 off: %s)",
                         s.fps[0], s.fps[2], viu_fsr3_pack_why(g_eng.telem.pack_why));
            else
                snprintf(msg, sizeof(msg), "%s: %u -> %u FPS%s",
                         gen_name, s.fps[0], s.fps[2], s.hdr_on ? " (HDR)" : "");
            set_msg(msg);
        }
    }
}
#endif
