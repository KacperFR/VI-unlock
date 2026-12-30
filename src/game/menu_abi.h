/* menu_abi.h -- Shared ABI between VI-unlock daemon and in-game GFx menu blob. */
#ifndef VIU_MENU_ABI_H
#define VIU_MENU_ABI_H

#include <stdint.h>

#define VIU_MENU_HDR_MAGIC   0x31554e454d554956ull /* "VIUMENU1" */
#define VIU_MENU_BOOT_MAGIC  0x31544f4f42554956ull /* "VIUBOOT1" */
#define VIU_MENU_BOOT_OFFSET 0xf40u                /* inside NG_SPARE_PATCH_LO..NG_SPARE_PATCH_HI */

#define VIU_GTAB_ROWS        17u

struct viu_menu_boot {
    uint64_t magic;              /* VIU_MENU_BOOT_MAGIC */
    uint64_t orig_acquire;       /* original *acquire_slot */
    uint64_t fn_mmap;            /* libkernel mmap */
    uint64_t map_bytes;          /* VIU_MENU_TOTAL_BYTES */
    volatile uint64_t mapped_va; /* written once by boot stub */
    volatile uint32_t lock;      /* atomic 0->1 gate inside boot stub */
    uint32_t gtab_installed;     /* 1 once Pause->Settings tab hooks are in */
    uint64_t gt_cave_va;         /* eboot cave used for Settings tab trampolines */
};

struct viu_menu_cfg {
    uint32_t fsr3_enabled;
    uint32_t fsr3_generator;
    uint32_t fsr3_mode;
    uint32_t render_res;
    uint32_t fsr3_anti_ghost;
    uint32_t fsr3_ui_masks;
    uint32_t fsr3_overlay;
    uint32_t fsr3_hud_box;
    uint32_t fsr3_sharpen;
    uint32_t fsr3_color;
    uint32_t fsr3_anti_lag;
    uint32_t fsr3_vrr_pace;
    uint32_t fsr3_queue;
    uint32_t fsr3_scenes;
    uint32_t motion_blur;
    uint32_t fsr3_hdr;
    uint32_t thermal_guard;
    uint32_t fps;
};

struct viu_menu_hdr {
    uint64_t magic;          /* VIU_MENU_HDR_MAGIC */
    uint64_t orig_acquire;   /* original *acquire_slot */
    uint64_t prev_pad;       /* original *pad_got_rva (padstub or scePadReadState) */
    uint64_t gfx_invoke;
    uint64_t gfx_set_member;
    uint64_t gfx_get_var;
    uint64_t gfx_get_mem;
    uint64_t gfx_invoke_mem;
    uint64_t gfx_release;

    /* Native Pause -> Settings -> VI-UNLOCK tab runtime addresses */
    uint32_t gtab_active;
    uint32_t gtab_host_seq;
    uint64_t gt_tab_alloc;
    uint64_t gt_tab_make;
    uint64_t gt_tab_class;
    uint64_t gt_tab_add;
    uint64_t gt_add_row;
    uint64_t gt_attr_slot2;
    uint64_t gt_tab_def_ptr;
    uint64_t gt_member_vt;
    uint64_t gt_fields[17];
    volatile uint32_t gtab_values[VIU_GTAB_ROWS];

    volatile uint32_t host_seq;
    uint32_t pad0;
    struct viu_menu_cfg host_cfg;

    volatile uint32_t menu_seq;
    volatile uint32_t reset_seq;
    struct viu_menu_cfg menu_cfg;

    volatile uint32_t menu_open;
    volatile uint32_t hud_ready;
    volatile uint32_t game_fps;
    volatile uint32_t shown_fps;
    volatile uint32_t generator;
    volatile uint32_t fg_state;
    char version[16];
};

#endif /* VIU_MENU_ABI_H */
