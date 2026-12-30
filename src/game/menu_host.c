/* menu_host.c -- Host manager for VI-unlock in-game GFx options menu. */
#include "menu_host.h"
#include "menu_abi.h"
#include "unlocker.h"
#include "../ps5/log.h"
#include "../ps5/proc.h"
#include "../fsr3/abi/common/ng_spare.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef HOST_TEST
#include "../gen_menu_blob.h"
_Static_assert(VIU_MENU_BOOT_OFFSET >= NG_SPARE_PATCH_LO + 0x40u &&
               VIU_MENU_BOOT_OFFSET + sizeof(struct viu_menu_boot) <= NG_SPARE_PATCH_HI,
               "menu_boot overlaps NG spare patch window");
#endif

static struct {
    enum viu_menu_state state;
    uint32_t  pid;
    long long start_us;
    uint64_t  base;
    uint64_t  boot_va;
    uint64_t  mapped_va;
    uint64_t  hdr_va;
    uint64_t  orig_acquire;
    uint32_t  last_menu_seq;
    uint32_t  last_reset_seq;
    int       cfg_dirty;
    int       hud_notified;
    unsigned long last_poll_ms;
} g_menu;

void viu_menu_reset(void) {
    memset(&g_menu, 0, sizeof(g_menu));
    g_menu.state = VIU_MENU_IDLE;
    g_menu.start_us = -1;
}

int viu_menu_is_armed(void) {
    return g_menu.state == VIU_MENU_WAIT || g_menu.state == VIU_MENU_RUNNING;
}

void viu_menu_mark_dirty(void) {
    if (g_menu.state == VIU_MENU_RUNNING)
        g_menu.cfg_dirty = 1;
}

static void cfg_to_menu(struct viu_menu_cfg *dst, const struct viu_config *src) {
    memset(dst, 0, sizeof(*dst));
    dst->fsr3_enabled    = src->fsr3_enabled;
    dst->fsr3_generator  = src->fsr3_generator;
    dst->fsr3_mode       = src->fsr3_mode;
    dst->render_res      = src->render_res;
    dst->fsr3_anti_ghost = src->fsr3_anti_ghost;
    dst->fsr3_ui_masks   = src->fsr3_ui_masks;
    dst->fsr3_overlay    = src->fsr3_overlay;
    dst->fsr3_hud_box    = src->fsr3_hud_box;
    dst->fsr3_sharpen    = src->fsr3_sharpen;
    dst->fsr3_color      = src->fsr3_color;
    dst->fsr3_anti_lag   = src->fsr3_anti_lag;
    dst->fsr3_vrr_pace   = src->fsr3_vrr_pace;
    dst->fsr3_queue      = src->fsr3_queue;
    dst->fsr3_scenes     = src->fsr3_scenes;
    dst->motion_blur     = src->motion_blur;
    dst->fsr3_hdr        = src->fsr3_hdr;
    dst->thermal_guard   = src->thermal_guard;
    dst->fps             = src->fps;
}

static void menu_to_cfg(struct viu_config *dst, const struct viu_menu_cfg *src) {
    dst->fsr3_enabled    = src->fsr3_enabled;
    dst->fsr3_generator  = src->fsr3_generator;
    dst->fsr3_mode       = src->fsr3_mode;
    dst->render_res      = src->render_res;
    dst->fsr3_anti_ghost = src->fsr3_anti_ghost;
    dst->fsr3_ui_masks   = src->fsr3_ui_masks;
    dst->fsr3_overlay    = src->fsr3_overlay;
    dst->fsr3_hud_box    = src->fsr3_hud_box;
    dst->fsr3_sharpen    = src->fsr3_sharpen;
    dst->fsr3_color      = src->fsr3_color;
    dst->fsr3_anti_lag   = src->fsr3_anti_lag;
    dst->fsr3_vrr_pace   = src->fsr3_vrr_pace;
    dst->fsr3_queue      = src->fsr3_queue;
    dst->fsr3_scenes     = src->fsr3_scenes;
    dst->motion_blur     = src->motion_blur;
    dst->fsr3_hdr        = src->fsr3_hdr;
    dst->thermal_guard   = src->thermal_guard;
    dst->fps             = src->fps;
    viu_config_clamp(dst);
}

#ifdef HOST_TEST
int viu_menu_arm(uint32_t pid, long long start_us, uint64_t base,
                 const struct viu_game_target *t, const struct viu_config *cfg) {
    (void)pid; (void)start_us; (void)base; (void)t; (void)cfg;
    return 0;
}
void viu_menu_tick(uint32_t pid, long long start_us, uint64_t base,
                   const struct viu_game_target *t, struct viu_config *cfg,
                   const struct viu_fsr3_telemetry *telem,
                   int *out_cfg_changed) {
    (void)pid; (void)start_us; (void)base; (void)t; (void)cfg; (void)telem;
    if (out_cfg_changed) *out_cfg_changed = 0;
}
#else

static const char *const k_kern_libs[] = { "libkernel.sprx", "libkernel_sys.sprx", "libkernel_web.sprx", NULL };

/* Emits x86_64 bootstrap stub:
 *   calls orig_acquire(rdi), then once via atomic lock calls mmap(0, map_bytes, 3, 0x1002, -1, 0)
 *   and stores result at boot_va + offsetof(viu_menu_boot, mapped_va). */
static size_t emit_boot_stub(uint8_t *out, size_t cap, uint64_t boot_va) {
    size_t n = 0;
    uint8_t code[128];
    size_t jnz_pos;

    /* push rbx; push r12; push r13; mov rbx, rdi; movabs r13, boot_va */
    code[n++] = 0x53;
    code[n++] = 0x41; code[n++] = 0x55;
    code[n++] = 0x41; code[n++] = 0x54;
    code[n++] = 0x48; code[n++] = 0x89; code[n++] = 0xfb;
    code[n++] = 0x49; code[n++] = 0xbd;
    memcpy(code + n, &boot_va, 8u); n += 8u;

    /* mov rax, [r13 + 8]; call rax; mov r12, rax */
    code[n++] = 0x49; code[n++] = 0x8b; code[n++] = 0x45; code[n++] = (uint8_t)offsetof(struct viu_menu_boot, orig_acquire);
    code[n++] = 0xff; code[n++] = 0xd0;
    code[n++] = 0x49; code[n++] = 0x89; code[n++] = 0xc4;

    /* xor eax, eax; mov ecx, 1; lock cmpxchg [r13 + 40], ecx; jnz done */
    code[n++] = 0x31; code[n++] = 0xc0;
    code[n++] = 0xb9; code[n++] = 0x01; code[n++] = 0x00; code[n++] = 0x00; code[n++] = 0x00;
    code[n++] = 0xf0; code[n++] = 0x41; code[n++] = 0x0f; code[n++] = 0xb1; code[n++] = 0x4d;
    code[n++] = (uint8_t)offsetof(struct viu_menu_boot, lock);
    code[n++] = 0x75;
    jnz_pos = n++;

    /* xor edi, edi; mov rsi, [r13+24]; mov edx, 3; mov ecx, 0x1002; mov r8d, -1; xor r9d, r9d */
    code[n++] = 0x31; code[n++] = 0xff;
    code[n++] = 0x49; code[n++] = 0x8b; code[n++] = 0x75; code[n++] = (uint8_t)offsetof(struct viu_menu_boot, map_bytes);
    code[n++] = 0xba; code[n++] = 0x03; code[n++] = 0x00; code[n++] = 0x00; code[n++] = 0x00;
    code[n++] = 0xb9; code[n++] = 0x02; code[n++] = 0x10; code[n++] = 0x00; code[n++] = 0x00;
    code[n++] = 0x41; code[n++] = 0xb8; code[n++] = 0xff; code[n++] = 0xff; code[n++] = 0xff; code[n++] = 0xff;
    code[n++] = 0x45; code[n++] = 0x31; code[n++] = 0xc9;
    /* mov rax, [r13+16]; call rax; cmp rax, -4096; jae done; mov [r13+32], rax */
    code[n++] = 0x49; code[n++] = 0x8b; code[n++] = 0x45; code[n++] = (uint8_t)offsetof(struct viu_menu_boot, fn_mmap);
    code[n++] = 0xff; code[n++] = 0xd0;
    code[n++] = 0x48; code[n++] = 0x3d; code[n++] = 0x00; code[n++] = 0xf0; code[n++] = 0xff; code[n++] = 0xff;
    code[n++] = 0x73; code[n++] = 0x04;
    code[n++] = 0x49; code[n++] = 0x89; code[n++] = 0x45; code[n++] = (uint8_t)offsetof(struct viu_menu_boot, mapped_va);

    code[jnz_pos] = (uint8_t)(n - (jnz_pos + 1u));
    /* done: mov rax, r12; pop r12; pop r13; pop rbx; ret */
    code[n++] = 0x4c; code[n++] = 0x89; code[n++] = 0xe0;
    code[n++] = 0x41; code[n++] = 0x5c;
    code[n++] = 0x41; code[n++] = 0x5d;
    code[n++] = 0x5b;
    code[n++] = 0xc3;

    if (n > cap)
        return 0;
    memset(out, 0xcc, cap);
    memcpy(out, code, n);
    return n;
}

static void apply_relr(uint8_t *img, uint64_t distance) {
    size_t i;
    uint64_t next = 0ull;
    for (i = 0; i < VIU_MENU_RELR_CNT; i++) {
        uint64_t entry = 0ull;
        memcpy(&entry, img + VIU_MENU_RELR_OFF + i * 8u, 8u);
        if ((entry & 1ull) == 0ull) {
            if (entry + 8u <= VIU_MENU_TOTAL_BYTES) {
                uint64_t v = 0ull;
                memcpy(&v, img + entry, 8u);
                v += distance;
                memcpy(img + entry, &v, 8u);
            }
            next = entry + 8ull;
        } else {
            uint32_t bit;
            for (bit = 0; bit < 63u; bit++) {
                if ((entry & (1ull << (bit + 1u))) != 0ull) {
                    uint64_t at = next + (uint64_t)bit * 8ull;
                    if (at + 8u <= VIU_MENU_TOTAL_BYTES) {
                        uint64_t v = 0ull;
                        memcpy(&v, img + at, 8u);
                        v += distance;
                        memcpy(img + at, &v, 8u);
                    }
                }
            }
            next += 63ull * 8ull;
        }
    }
}

int viu_menu_arm(uint32_t pid, long long start_us, uint64_t base,
                 const struct viu_game_target *t, const struct viu_config *cfg) {
    uint64_t cur_acq = 0, cave_va = 0, fn_mmap = 0;
    uint64_t boot_va = base + t->shared_page_rva + VIU_MENU_BOOT_OFFSET;
    struct viu_menu_boot boot;
    uint8_t stub[128], verify[128];

    viu_menu_reset();
    if (!t || !t->acquire_slot_rva || !t->acquire_routine_rva || !t->gfx_invoke_rva)
        return 0;

    g_menu.pid      = pid;
    g_menu.start_us = start_us;
    g_menu.base     = base;
    g_menu.boot_va  = boot_va;

    if (!viu_proc_hold(pid, start_us))
        return 0;

    /* Check if a previous VI-unlock instance already mapped the menu core */
    if (viu_mem_read(pid, boot_va, &boot, sizeof(boot)) == 0 &&
        boot.magic == VIU_MENU_BOOT_MAGIC && boot.mapped_va != 0ull) {
        struct viu_menu_hdr hdr;
        uint64_t hdr_va = boot.mapped_va + VIU_MENU_OFF_HDR;
        if (viu_mem_read(pid, hdr_va, &hdr, sizeof(hdr)) == 0 &&
            hdr.magic == VIU_MENU_HDR_MAGIC) {
            g_menu.mapped_va      = boot.mapped_va;
            g_menu.hdr_va         = hdr_va;
            g_menu.orig_acquire   = hdr.orig_acquire;
            g_menu.last_menu_seq  = hdr.menu_seq;
            g_menu.last_reset_seq = hdr.reset_seq;
            g_menu.state          = VIU_MENU_RUNNING;
            g_menu.hud_notified   = 1;
            if (cfg) {
                cfg_to_menu(&hdr.host_cfg, cfg);
                hdr.host_seq++;
                snprintf(hdr.version, sizeof(hdr.version), "%s", VIU_VERSION);
                viu_mem_write_rw(pid, hdr_va, &hdr, sizeof(hdr));
            }
            viu_proc_resume(pid);
            viu_log("OK", "menu: re-attached to in-game GFx menu @ 0x%llx",
                    (unsigned long long)g_menu.mapped_va);
            return 1;
        }
    }

    if (viu_mem_read(pid, base + t->acquire_slot_rva, &cur_acq, 8u) != 0 ||
        cur_acq != base + t->acquire_routine_rva) {
        viu_proc_resume(pid);
        viu_log("WARN", "menu: acquire_slot 0x%llx != expected 0x%llx; skipping in-game menu",
                (unsigned long long)cur_acq, (unsigned long long)(base + t->acquire_routine_rva));
        g_menu.state = VIU_MENU_ERROR;
        return 0;
    }

    fn_mmap = viu_sym_resolve_held(pid, start_us, k_kern_libs, "mmap", NULL);
    if (!fn_mmap) {
        viu_proc_resume(pid);
        viu_log("WARN", "menu: mmap symbol not found; skipping in-game menu");
        g_menu.state = VIU_MENU_ERROR;
        return 0;
    }

    if (!viu_vma_find_exec_cave_ex(pid, sizeof(stub), NULL, 0u, &cave_va) ||
        emit_boot_stub(stub, sizeof(stub), boot_va) == 0) {
        viu_proc_resume(pid);
        viu_log("WARN", "menu: no exec cave for menu bootstrap");
        g_menu.state = VIU_MENU_ERROR;
        return 0;
    }

    memset(&boot, 0, sizeof(boot));
    boot.magic        = VIU_MENU_BOOT_MAGIC;
    boot.orig_acquire = cur_acq;
    boot.fn_mmap      = fn_mmap;
    boot.map_bytes    = VIU_MENU_TOTAL_BYTES;

    if (viu_mem_write_rw(pid, boot_va, &boot, sizeof(boot)) != 0 ||
        viu_mem_write_code(pid, cave_va, stub, sizeof(stub)) != 0 ||
        viu_mem_read(pid, cave_va, verify, sizeof(verify)) != 0 ||
        memcmp(verify, stub, sizeof(stub)) != 0 ||
        viu_mem_write_rw(pid, base + t->acquire_slot_rva, &cave_va, 8u) != 0) {
        viu_mem_write_rw(pid, base + t->acquire_slot_rva, &cur_acq, 8u);
        viu_proc_resume(pid);
        viu_log("WARN", "menu: failed arming boot stub");
        g_menu.state = VIU_MENU_ERROR;
        return 0;
    }

    viu_proc_resume(pid);
    g_menu.orig_acquire = cur_acq;
    g_menu.state = VIU_MENU_WAIT;
    viu_log("OK", "menu: boot stub armed @ 0x%llx; waiting for render thread mmap",
            (unsigned long long)cave_va);
    return 1;
}

static int deploy_menu_core(uint32_t pid, long long start_us, uint64_t base,
                            const struct viu_game_target *t, const struct viu_config *cfg,
                            uint64_t mapped_va) {
    uint8_t *img;
    struct viu_menu_hdr hdr;
    uint64_t prev_pad = 0, render_va, pad_va;
    int mrc;

    img = (uint8_t *)calloc(1u, VIU_MENU_TOTAL_BYTES);
    if (!img)
        return 0;
    memcpy(img, VIU_MENU_IMG, VIU_MENU_IMG_LEN);
    apply_relr(img, mapped_va);

    if (!viu_proc_hold(pid, start_us)) {
        free(img);
        return 0;
    }

    /* Restore original acquire_slot briefly while uploading image */
    viu_mem_write_rw(pid, base + t->acquire_slot_rva, &g_menu.orig_acquire, 8u);

    if (viu_mem_read(pid, base + t->pad_got_rva, &prev_pad, 8u) != 0 || prev_pad == 0ull) {
        viu_proc_resume(pid);
        free(img);
        return 0;
    }

    memcpy(&hdr, img + VIU_MENU_OFF_HDR, sizeof(hdr));
    hdr.magic          = VIU_MENU_HDR_MAGIC;
    hdr.orig_acquire   = g_menu.orig_acquire;
    hdr.prev_pad       = prev_pad;
    hdr.gfx_invoke     = base + t->gfx_invoke_rva;
    hdr.gfx_set_member = base + t->gfx_set_member_rva;
    hdr.gfx_get_var    = base + t->gfx_get_var_rva;
    hdr.gfx_get_mem    = base + t->gfx_get_mem_rva;
    hdr.gfx_invoke_mem = base + t->gfx_invoke_mem_rva;
    hdr.gfx_release    = base + t->gfx_release_rva;
    hdr.host_seq       = 1u;
    if (cfg)
        cfg_to_menu(&hdr.host_cfg, cfg);
    snprintf(hdr.version, sizeof(hdr.version), "%s", VIU_VERSION);
    memcpy(img + VIU_MENU_OFF_HDR, &hdr, sizeof(hdr));

    if (viu_mem_write_rw(pid, mapped_va, img, VIU_MENU_TOTAL_BYTES) != 0) {
        viu_proc_resume(pid);
        free(img);
        return 0;
    }
    free(img);

    mrc = viu_mprotect_rwx_held(pid, start_us, mapped_va, VIU_MENU_CODE_BYTES);
    if (mrc != 0) {
        viu_proc_resume(pid);
        viu_log("WARN", "menu: mprotect RWX failed (rc=%d)", mrc);
        return 0;
    }

    render_va = mapped_va + VIU_MENU_OFF_RENDER;
    pad_va    = mapped_va + VIU_MENU_OFF_PAD;
    if (viu_mem_write_rw(pid, base + t->acquire_slot_rva, &render_va, 8u) != 0 ||
        viu_mem_write_code(pid, base + t->pad_got_rva, &pad_va, 8u) != 0) {
        viu_mem_write_rw(pid, base + t->acquire_slot_rva, &g_menu.orig_acquire, 8u);
        viu_proc_resume(pid);
        return 0;
    }

    viu_proc_resume(pid);
    g_menu.mapped_va = mapped_va;
    g_menu.hdr_va    = mapped_va + VIU_MENU_OFF_HDR;
    g_menu.state     = VIU_MENU_RUNNING;
    viu_log("OK", "menu: in-game GFx menu live @ 0x%llx (prev_pad=0x%llx)",
            (unsigned long long)mapped_va, (unsigned long long)prev_pad);
    return 1;
}

void viu_menu_tick(uint32_t pid, long long start_us, uint64_t base,
                   const struct viu_game_target *t, struct viu_config *cfg,
                   const struct viu_fsr3_telemetry *telem,
                   int *out_cfg_changed) {
    unsigned long now = viu_uptime_ms();

    if (out_cfg_changed)
        *out_cfg_changed = 0;
    if (g_menu.state == VIU_MENU_IDLE || g_menu.state == VIU_MENU_ERROR)
        return;

    if (g_menu.state == VIU_MENU_WAIT) {
        struct viu_menu_boot boot;
        if (now - g_menu.last_poll_ms < 50ul)
            return;
        g_menu.last_poll_ms = now;
        if (viu_mem_read(pid, g_menu.boot_va, &boot, sizeof(boot)) != 0 || boot.mapped_va == 0ull)
            return;
        if (!deploy_menu_core(pid, start_us, base, t, cfg, boot.mapped_va))
            g_menu.state = VIU_MENU_ERROR;
        return;
    }

    if (g_menu.state == VIU_MENU_RUNNING) {
        struct viu_menu_hdr hdr;
        unsigned long interval = 120ul;
        if (now - g_menu.last_poll_ms < interval)
            return;
        g_menu.last_poll_ms = now;

        if (viu_mem_read(pid, g_menu.hdr_va, &hdr, sizeof(hdr)) != 0 ||
            hdr.magic != VIU_MENU_HDR_MAGIC)
            return;

        if (hdr.hud_ready && !g_menu.hud_notified) {
            g_menu.hud_notified = 1;
            viu_notify("VI-unlock v%s: In-game menu ready\nPress L1 + R1 + D-Pad Down", VIU_VERSION);
        }

        if (hdr.reset_seq != g_menu.last_reset_seq && cfg) {
            g_menu.last_reset_seq = hdr.reset_seq;
            g_menu.last_menu_seq  = hdr.menu_seq;
            viu_config_defaults(cfg);
            viu_config_save(cfg, VIU_CONFIG_PATH);
            g_menu.cfg_dirty = 1;
            if (out_cfg_changed) *out_cfg_changed = 1;
            viu_log("INFO", "menu: defaults restored from in-game menu");
        } else if (hdr.menu_seq != g_menu.last_menu_seq && cfg) {
            g_menu.last_menu_seq = hdr.menu_seq;
            menu_to_cfg(cfg, &hdr.menu_cfg);
            viu_config_save(cfg, VIU_CONFIG_PATH);
            if (out_cfg_changed) *out_cfg_changed = 1;
            viu_log("INFO", "menu: updated config from in-game menu (en=%u gen=%u mode=%u res=%u)",
                    cfg->fsr3_enabled, cfg->fsr3_generator, cfg->fsr3_mode, cfg->render_res);
        }

        /* Push live telemetry + host config changes back to in-game menu */
        {
            uint32_t gfps = telem ? telem->game_fps : 0u;
            uint32_t sfps = telem ? telem->shown_fps : 0u;
            uint32_t gen  = telem ? telem->generator : (cfg ? cfg->fsr3_generator : 1u);
            uint32_t st   = telem ? telem->state : 0u;
            int need_wr = g_menu.cfg_dirty ||
                          (hdr.game_fps != gfps || hdr.shown_fps != sfps ||
                           hdr.generator != gen || hdr.fg_state != st);
            if (need_wr) {
                if (g_menu.cfg_dirty && cfg) {
                    cfg_to_menu(&hdr.host_cfg, cfg);
                    hdr.host_seq++;
                    g_menu.cfg_dirty = 0;
                    viu_mem_write_rw(pid, g_menu.hdr_va + offsetof(struct viu_menu_hdr, host_seq),
                                     (const void *)&hdr.host_seq,
                                     sizeof(hdr.host_seq) + sizeof(hdr.pad0) + sizeof(hdr.host_cfg));
                }
                viu_mem_write_rw(pid, g_menu.hdr_va + offsetof(struct viu_menu_hdr, game_fps),
                                 &gfps, 4u);
                viu_mem_write_rw(pid, g_menu.hdr_va + offsetof(struct viu_menu_hdr, shown_fps),
                                 &sfps, 4u);
                viu_mem_write_rw(pid, g_menu.hdr_va + offsetof(struct viu_menu_hdr, generator),
                                 &gen, 4u);
                viu_mem_write_rw(pid, g_menu.hdr_va + offsetof(struct viu_menu_hdr, fg_state),
                                 &st, 4u);
            }
        }
    }
}
#endif
