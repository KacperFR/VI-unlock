/* config.h -- Persistent Frame Generation configuration for VI-unlock (/data/vi-unlock/config.txt). */
#ifndef VIU_CONFIG_H
#define VIU_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#define VIU_VERSION      "0.0.5"
#define VIU_CONFIG_PATH  "/data/vi-unlock/config.txt"
#define VIU_DEFAULT_PORT 6170u

enum viu_fg_generator {
    VIU_GEN_MOTION = 0,
    VIU_GEN_FSR3   = 1,
    VIU_GEN_LSFG4  = 2, /* needs the user's own pack (/data/vi-unlock/lsfg4.ngp), else MOTION runs */
};

enum viu_fsr3_mode {
    VIU_MODE_30_TO_60  = 0,
    VIU_MODE_40_TO_120 = 1,
    VIU_MODE_60_TO_120 = 2,
    VIU_MODE_UNLOCKED  = 3,
};

struct viu_config {
    uint32_t fsr3_enabled;    /* 0/1: Frame Generation (FSR 3.1 / MOTION / LSFG 4) */
    uint32_t fsr3_generator;  /* 0=MOTION, 1=FSR 3.1 (default), 2=LSFG 4 */
    uint32_t fsr3_mode;       /* 0=30->60, 1=40->120, 2=60->120, 3=Unlocked */
    uint32_t fsr3_anti_ghost; /* 0=Stock, 1=Clean (default), 2=Strong */
    uint32_t fsr3_ui_masks;   /* 0=OFF, 1=Exact 4K UI Masks (default), 2=Debug Magenta */
    uint32_t fsr3_hud;        /* 0=Auto, 1=Always, 2=None */
    uint32_t fsr3_scenes;     /* 0=REAL, 1=BLEND, 2=MIXED */
    uint32_t fsr3_anti_lag;   /* 0/1: pre-input controller pacer */
    uint32_t fsr3_vrr_pace;   /* 0=OFF, 1=Auto VRR (default), 2=Force VRR */
    uint32_t fsr3_queue;      /* 1..4 flip queue depth (default 2) */
    uint32_t fsr3_sharpen;    /* 0..100 sharpening % (default 40) */
    uint32_t fsr3_color;      /* 0=OFF, 1=Subtle, 2=Vivid, 3=Cinema */
    uint32_t fsr3_hdr;        /* 0=Auto, 1=Force 10-bit, 2=Force 8-bit */
    uint32_t fsr3_overlay;    /* 0=OFF (default), 1=FPS, 2=Stats, 3=Graph */
    uint32_t fsr3_hud_box;    /* 0..100 HUD box opacity % (0=clean floating text) */
    uint32_t render_res;      /* 0=Auto (1080p Base/Stock Pro), 1=1080p, 2=1188p, 3=1260p, 4=1440p */
    uint32_t thermal_guard;   /* 0=OFF, 1=ON (default: warn if CPU >= 82C) */
    uint32_t fps;             /* 30/40/60 base FPS cap */
    uint32_t motion_blur;     /* 0=OFF (default), 1=ON */
    uint32_t web_port;        /* default 6170 */
};

void viu_config_defaults(struct viu_config *cfg);
void viu_config_clamp(struct viu_config *cfg);
int  viu_config_set_kv(struct viu_config *cfg, const char *key, const char *val);
int  viu_config_load(struct viu_config *cfg, const char *path);
int  viu_config_save(const struct viu_config *cfg, const char *path);
const char *viu_generator_name(uint32_t generator);
int  viu_config_to_json(const struct viu_config *cfg, char *buf, size_t cap);

#endif /* VIU_CONFIG_H */
