/* targets.c -- GTA VI 01.003.001 & 01.000-01.002 target descriptors & detection. */
#include "targets.h"
#include "../ps5/log.h"
#include "../ps5/proc.h"

#include <string.h>

static const struct viu_game_target g_targets[] = {
    /* 0: GTA VI 01.003.001 (PPSA38500 / PPSA01547 / PPSA29660) */
    {
        .version_name         = "01.003.001",
        .pool_rvas            = {
            0x00806e3bu, 0x00c41dd8u, 0x00c42009u, 0x063b8558u, 0x066c1db2u,
            0x083f7794u, 0x083f7b84u, 0x084b84b4u, 0x08a6d8ccu, 0x08a6df48u
        },
        .target_ft_us_rva     = 0x0e2da8a0u,
        .req_framelock_rva    = 0x0e6d8228u,
        .app_framelock_rva    = 0x0e2db954u,
        .min_frame_sec_rva    = 0x0ab01fdcu,
        .target_frame_sec_rva = 0x0ab01fe0u,
        .motion_blur_flag_rva = 0x0c546a5cu,
        .taa2u_scale_rva      = 0x061f98e0u,
        .taa2u_exec_rva       = 0x061f9980u,
        .pssr_exec_rva        = 0x061f5780u,
        .taa2u_vtable_rva     = 0x0a2a8638u,
        .pssr_vtable_rva      = 0x0a2a8598u,
        .upscaler_active_rva  = 0x0b32ed18u,
        .taa2u_obj_rva        = 0x0b32f990u,
        .got_lo_rva           = 0x0a346000u,
        .got_hi_rva           = 0x0a348000u,
        .flip_got_rva         = 0x0a3477b8u,
        .reg_bufs2_got_rva    = 0x0a346b20u,
        .pad_got_rva          = 0x0a346878u,
        .acquire_slot_rva     = 0x0a226ec0u,
        .acquire_routine_rva  = 0x0194fbf0u,
        .gfx_invoke_rva       = 0x01e7b2b0u,
        .gfx_set_member_rva   = 0x01e6a0c0u,
        .gfx_get_var_rva      = 0x08d43eb0u,
        .gfx_get_mem_rva      = 0x00335fd0u,
        .gfx_invoke_mem_rva   = 0x0239d040u,
        .gfx_release_rva      = 0x0239cd40u,
        .shared_page_rva      = 0x0e6e3000u,
        .image_end_rva        = 0x0e6e4000u,
    },
    /* 1: GTA VI 01.000.000 - 01.002.002 */
    {
        .version_name         = "01.000-01.002",
        .pool_rvas            = {
            0x00c7a3e1u, 0x00c7a627u, 0x0148f3b7u, 0x064a230eu, 0x067a2cf2u,
            0x08480de4u, 0x084811d7u, 0x085443a4u, 0x08b032ecu, 0x08b03968u
        },
        .target_ft_us_rva     = 0x0e3be220u,
        .req_framelock_rva    = 0x0e7bbb08u,
        .app_framelock_rva    = 0x0e3bf2d4u,
        .min_frame_sec_rva    = 0x0aba216cu,
        .target_frame_sec_rva = 0x0aba2170u,
        .motion_blur_flag_rva = 0x0c621b5cu,
        .taa2u_scale_rva      = 0u,
        .taa2u_exec_rva       = 0x06281cf0u,
        .pssr_exec_rva        = 0x0627da60u,
        .taa2u_vtable_rva     = 0x0a34b978u,
        .pssr_vtable_rva      = 0x0a34b8d8u,
        .upscaler_active_rva  = 0x0b3d2138u,
        .taa2u_obj_rva        = 0x0b3d2db0u,
        .got_lo_rva           = 0x0a3ea000u,
        .got_hi_rva           = 0x0a3ec000u,
        .flip_got_rva         = 0x0a3eb6c0u,
        .reg_bufs2_got_rva    = 0x0a3eaa28u,
        .pad_got_rva          = 0x0a3ea780u,
        .acquire_slot_rva     = 0x0a2caff0u,
        .acquire_routine_rva  = 0x01753b30u,
        .gfx_invoke_rva       = 0x01d4f9b0u,
        .gfx_set_member_rva   = 0x01d4c170u,
        .gfx_get_var_rva      = 0x08ddf110u,
        .gfx_get_mem_rva      = 0x01d49810u,
        .gfx_invoke_mem_rva   = 0x01d516d0u,
        .gfx_release_rva      = 0x01d513d0u,
        .shared_page_rva      = 0x0e7c7000u,
        .image_end_rva        = 0x0e7c8000u,
    },
};

size_t viu_target_count(void) {
    return sizeof(g_targets) / sizeof(g_targets[0]);
}

const struct viu_game_target *viu_target_by_index(size_t idx) {
    if (idx >= viu_target_count())
        return NULL;
    return &g_targets[idx];
}

static int probe_pool_magic(uint32_t pid, uint64_t base, const struct viu_game_target *t) {
    uint64_t val = 0;
    if (viu_mem_read(pid, base + t->pool_rvas[0], &val, sizeof(val)) != 0)
        return -1;
    if (val == VIU_POOL_STOCK_BYTES)
        return 1;
    if (val >= 0x100000000ull && val < VIU_POOL_STOCK_BYTES && (val & 0xfffffull) == 0ull)
        return 1;
    return 0;
}

const struct viu_game_target *viu_target_detect(uint32_t pid, uint64_t base, int *out_xom) {
    size_t i;
    int saw_unreadable = 0;

    if (out_xom)
        *out_xom = 0;

    for (i = 0; i < viu_target_count(); i++) {
        int rc = probe_pool_magic(pid, base, &g_targets[i]);
        if (rc == 1) {
            viu_log("OK", "target: matched GTA VI %s (Full Mode)", g_targets[i].version_name);
            return &g_targets[i];
        }
        if (rc < 0)
            saw_unreadable = 1;
    }

    if (saw_unreadable) {
        if (out_xom)
            *out_xom = 1;
        for (i = 0; i < viu_target_count(); i++) {
            struct viu_vma vma;
            if (viu_vma_find(pid, base + g_targets[i].shared_page_rva, 0x1000u, &vma) &&
                vma.end == base + g_targets[i].image_end_rva) {
                viu_log("WARN", "target: retail XOM detected; matched GTA VI %s (Data-Only Mode)",
                        g_targets[i].version_name);
                return &g_targets[i];
            }
        }
    }
    return NULL;
}
