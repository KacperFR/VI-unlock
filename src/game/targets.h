/* targets.h -- GTA VI binary target profiles (01.003.001 & 01.000-01.002). */
#ifndef VIU_TARGETS_H
#define VIU_TARGETS_H

#include <stddef.h>
#include <stdint.h>

#define VIU_POOL_SLOTS       10u
#define VIU_POOL_STOCK_BYTES 0x185c00000ull /* 6236 MB default main pool */

struct viu_game_target {
    const char *version_name;

    /* Main pool immediate sites (.text RVAs) */
    uint32_t pool_rvas[VIU_POOL_SLOTS];

    /* RW data globals (.bss / .data RVAs) */
    uint32_t target_ft_us_rva;      /* uint32_t target frame time in us */
    uint32_t req_framelock_rva;     /* uint32_t requested lock */
    uint32_t app_framelock_rva;     /* uint32_t applied lock */
    uint32_t min_frame_sec_rva;     /* float min frame step */
    uint32_t target_frame_sec_rva;  /* float target frame step */
    uint32_t motion_blur_flag_rva;  /* uint8_t live motion blur enable */

    /* Upscaler vtables, render scale site & runtime pointers */
    uint32_t taa2u_scale_rva;       /* vbroadcastss xmm0, [rip+disp32] (0 = auto-scan) */
    uint32_t taa2u_exec_rva;
    uint32_t pssr_exec_rva;
    uint32_t taa2u_vtable_rva;
    uint32_t pssr_vtable_rva;
    uint32_t upscaler_active_rva;
    uint32_t taa2u_obj_rva;

    /* GOT slots (.data.rel.ro) */
    uint32_t got_lo_rva;
    uint32_t got_hi_rva;
    uint32_t flip_got_rva;          /* sceAgcDcbSetFlip GOT slot */
    uint32_t reg_bufs2_got_rva;     /* sceVideoOutRegisterBuffers2 GOT slot */
    uint32_t pad_got_rva;           /* scePadReadState GOT slot */

    /* In-game Scaleform GFx menu hooks & functions (0 = unsupported) */
    uint32_t acquire_slot_rva;
    uint32_t acquire_routine_rva;
    uint32_t gfx_invoke_rva;
    uint32_t gfx_set_member_rva;
    uint32_t gfx_get_var_rva;
    uint32_t gfx_get_mem_rva;
    uint32_t gfx_invoke_mem_rva;
    uint32_t gfx_release_rva;

    /* Native GTA VI Pause -> Settings tab hooks & metadata RVAs (0 = unsupported) */
    uint32_t gt_text_site_rva;
    uint32_t gt_tab_site_rva;
    uint32_t gt_rows_site_rva;
    uint32_t gt_tab_alloc_rva;
    uint32_t gt_tab_make_rva;
    uint32_t gt_tab_class_rva;
    uint32_t gt_tab_add_rva;
    uint32_t gt_all_rows_rva;
    uint32_t gt_add_row_rva;
    uint32_t gt_attr_slot2_rva;
    uint32_t gt_tab_def_ptr_rva;
    uint32_t gt_member_vt_rva;
    uint32_t gt_field_rvas[17];

    /* Trailing RW slack page strictly past __bss_end (never zeroed by crt0) */
    uint32_t shared_page_rva;
    uint32_t image_end_rva;
};

size_t viu_target_count(void);
const struct viu_game_target *viu_target_by_index(size_t idx);
const struct viu_game_target *viu_target_detect(uint32_t pid, uint64_t base, int *out_xom);

#endif /* VIU_TARGETS_H */
