/* unlocker.c -- Main pool cut, internal render scale & live FPS / Motion Blur controls. */
#include "unlocker.h"
#include "../ps5/log.h"
#include "../ps5/proc.h"

#include <string.h>

#define VIU_FSR3_POOL_RESERVE (1024ull * 1024ull * 1024ull)
/* Reserved game-patch data slot inside the 4 KiB spare page (NG_SPARE_PATCH_LO = 0xf00). */
#define VIU_SCALE_SLOT_OFFSET 0xf00u

int viu_unlock_reserve_pool(uint32_t pid, uint64_t base, const struct viu_game_target *t) {
    uint64_t target_pool = VIU_POOL_STOCK_BYTES - VIU_FSR3_POOL_RESERVE;
    uint64_t saved[VIU_POOL_SLOTS];
    size_t i;

    for (i = 0; i < VIU_POOL_SLOTS; i++) {
        if (viu_mem_read(pid, base + t->pool_rvas[i], &saved[i], 8u) != 0)
            return 0;
        if (saved[i] != VIU_POOL_STOCK_BYTES && saved[i] != target_pool)
            return 0;
    }
    for (i = 0; i < VIU_POOL_SLOTS; i++) {
        if (saved[i] == target_pool)
            continue;
        if (viu_mem_write_code(pid, base + t->pool_rvas[i], &target_pool, 8u) != 0) {
            size_t j;
            for (j = 0; j < i; j++)
                viu_mem_write_code(pid, base + t->pool_rvas[j], &saved[j], 8u);
            return 0;
        }
    }
    viu_log("OK", "unlocker: reserved 1024 MB from main pool (%llu -> %llu MB)",
            (unsigned long long)(VIU_POOL_STOCK_BYTES >> 20),
            (unsigned long long)(target_pool >> 20));
    return 1;
}

int viu_unlock_apply_render_scale(uint32_t pid, uint64_t base,
                                  const struct viu_game_target *t,
                                  const struct viu_config *cfg,
                                  int is_pro) {
    static const uint8_t k_vbroadcast_xmm0[5] = { 0xc4, 0xe2, 0x79, 0x18, 0x05 };
    uint32_t mode = cfg ? cfg->render_res : 0u;
    float scale = 0.0f;
    const char *label = "2560x1440 (Stock)";
    uint32_t site_rva = 0u;

    /* Resolve Auto mode: 1080p on Base PS5 for locked 30->60 FSR 3.1 headroom */
    if (mode == 0u) {
        if (!is_pro) {
            mode = 1u; /* 1920x1080 on Base PS5 */
        } else if (cfg && (cfg->fsr3_mode == VIU_MODE_40_TO_120 || cfg->fsr3_mode == VIU_MODE_60_TO_120)) {
            mode = 2u; /* 2112x1188 for 120Hz Pro targets */
        } else {
            mode = 4u; /* Stock 2560x1440 on Pro 30->60 */
        }
    }

    if (mode == 1u)      { scale = 0.50006f; label = "1920x1080"; }
    else if (mode == 2u) { scale = 0.55006f; label = "2112x1188"; }
    else if (mode == 3u) { scale = 0.58340f; label = "2240x1260"; }
    else {
        viu_log("INFO", "unlocker: internal render %s (no scale patch)", label);
        return 1;
    }

    /* Verify exact vbroadcastss xmm0, [rip+disp32] site (known RVA or small window before taa2u_exec) */
    if (t->taa2u_scale_rva) {
        uint8_t b[9];
        if (viu_mem_read(pid, base + t->taa2u_scale_rva, b, sizeof(b)) == 0 &&
            memcmp(b, k_vbroadcast_xmm0, sizeof(k_vbroadcast_xmm0)) == 0) {
            site_rva = t->taa2u_scale_rva;
        }
    }
    if (!site_rva && t->taa2u_exec_rva > 0x120u) {
        uint8_t win[0x120];
        uint32_t lo = t->taa2u_exec_rva - (uint32_t)sizeof(win);
        if (viu_mem_read(pid, base + lo, win, sizeof(win)) == 0) {
            size_t off;
            for (off = 0; off + 9u <= sizeof(win); off++) {
                if (memcmp(win + off, k_vbroadcast_xmm0, sizeof(k_vbroadcast_xmm0)) == 0) {
                    site_rva = lo + (uint32_t)off;
                    break;
                }
            }
        }
    }
    if (!site_rva) {
        viu_log("WARN", "unlocker: taa2u_scale site not found; staying at stock 1440p");
        return 0;
    }

    uint64_t slot_va = base + t->shared_page_rva + VIU_SCALE_SLOT_OFFSET;
    uint64_t insn_va = base + site_rva;
    int64_t diff = (int64_t)slot_va - (int64_t)(insn_va + 9ull);
    if (diff < -0x7fffffffll || diff > 0x7fffffffll) {
        viu_log("WARN", "unlocker: taa2u_scale displacement out of range");
        return 0;
    }
    int32_t disp = (int32_t)diff;

    if (viu_mem_write_rw(pid, slot_va, &scale, sizeof(scale)) != 0 ||
        viu_mem_write_code(pid, insn_va + 5ull, &disp, sizeof(disp)) != 0) {
        viu_log("WARN", "unlocker: failed patching taa2u_scale at 0x%llx", (unsigned long long)insn_va);
        return 0;
    }

    viu_log("OK", "unlocker: internal render %s (scale=%.5f, taa2u @ 0x%llx -> slot 0x%llx)",
            label, (double)scale, (unsigned long long)insn_va, (unsigned long long)slot_va);
    return 1;
}

int viu_unlock_apply_live(uint32_t pid, uint64_t base,
                          const struct viu_game_target *t,
                          const struct viu_config *cfg,
                          int hz120_granted) {
    uint8_t mb = (cfg->fsr3_enabled || !cfg->motion_blur) ? 0u : 1u;
    viu_mem_write_rw(pid, base + t->motion_blur_flag_rva, &mb, sizeof(mb));

    if (cfg->fsr3_enabled) {
        /* FSR 3.1 core owns frame-time pacing via step_at & rate_own_at */
        viu_log("OK", "unlocker: FSR 3.1 pacing active (mb=%u, hz120=%d)", mb, hz120_granted);
        return 0;
    }

    uint32_t eff_fps = cfg->fps;
    uint32_t ft_us;
    float min_sec = 1.0f / 3000.0f;

    if (eff_fps < 30u) eff_fps = 30u;
    if (eff_fps > 120u) eff_fps = 120u;

    ft_us = (eff_fps == 30u) ? 33333u :
            (eff_fps == 40u) ? 25000u :
            (eff_fps == 60u) ? 16666u : (1000000u / eff_fps);

    viu_mem_write_rw(pid, base + t->target_ft_us_rva, &ft_us, sizeof(ft_us));
    viu_mem_write_rw(pid, base + t->min_frame_sec_rva, &min_sec, sizeof(min_sec));
    viu_mem_write_rw(pid, base + t->target_frame_sec_rva, &min_sec, sizeof(min_sec));

    viu_log("OK", "unlocker: live pacing (base_fps=%u, ft=%u us, mb=%u)",
            eff_fps, ft_us, mb);
    return 0;
}
