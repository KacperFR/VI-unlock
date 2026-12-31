/* fsr3_host.h -- VI-unlock native PS5 AMD FSR 3.1 host manager. */
#ifndef VIU_FSR3_HOST_H
#define VIU_FSR3_HOST_H

#include "../config/config.h"
#include "../game/targets.h"
#include "abi/common/ng_switch.h"

#include <stddef.h>
#include <stdint.h>

enum viu_fsr3_state {
    VIU_FSR3_IDLE      = 0,
    VIU_FSR3_WAIT_REG  = 1,
    VIU_FSR3_WAIT_FLIP = 2,
    VIU_FSR3_WAIT_LOAD = 3,
    VIU_FSR3_RUNNING   = 4,
    VIU_FSR3_ERROR     = 5,
};

struct viu_fsr3_telemetry {
    uint32_t state;
    uint32_t generator; /* 0=MOTION, 1=FSR 3.1, 2=LSFG 4 (the setting; pack_state says whether it runs) */
    uint32_t mode;
    uint32_t game_fps;
    uint32_t gen_fps;
    uint32_t shown_fps;
    uint32_t hdr_on;
    uint32_t ui_masks_on;
    uint32_t hz120_granted;
    uint32_t upscaler_calls;
    uint32_t fsr3_frames;
    uint32_t warp_frames;
    uint32_t mix_frames;
    uint32_t fsr3_state;
    uint32_t pack_state;  /* enum ng_pack_state (abi/common/ng_pace.h) */
    uint32_t pack_why;    /* enum ng_pack_why */
    uint32_t pack_frames; /* game frames LSFG 4 added frames to */
    uint32_t fail_code;
    char     status_msg[96];
};

#define VIU_BUNDLE_SIZE    4352u
#define VIU_OFF_REGSTUB       0u
#define VIU_OFF_STUB       1536u
#define VIU_OFF_APPLYSTUB  3584u
#define VIU_OFF_PADSTUB    4224u

/* Pure testable helpers */
void viu_fsr3_fill_cfg(struct ng_cfg *out, const struct viu_config *cfg);
const char *viu_fsr3_pack_why(uint32_t why);
int  viu_fsr3_build_bundle(uint8_t bundle[VIU_BUNDLE_SIZE], uint64_t shared_at,
                           const uint8_t *regstub, size_t regstub_len,
                           const uint8_t *stub, size_t stub_len,
                           const uint8_t *applystub, size_t applystub_len,
                           const uint8_t *padstub, size_t padstub_len);
int  viu_fsr3_region_ok(uint64_t at, uint64_t bytes, uint64_t want, uint64_t align,
                        uint64_t img_lo, uint64_t img_hi,
                        uint64_t blk_lo, uint64_t blk_hi);

void viu_fsr3_reset(void);
int  viu_fsr3_arm(uint32_t pid, long long start_us, uint64_t base,
                  const struct viu_game_target *t, const struct viu_config *cfg,
                  int is_pro, int pool_cut_ok);
void viu_fsr3_mark_dirty(const struct viu_config *cfg);
void viu_fsr3_tick(uint32_t pid, long long start_us, uint64_t base,
                   const struct viu_game_target *t, const struct viu_config *cfg,
                   int cpu_c, int soc_c, int *out_hz120_changed, int *out_hz120_val);
void viu_fsr3_get_telemetry(struct viu_fsr3_telemetry *out);

#endif /* VIU_FSR3_HOST_H */
