/* menu_host.h -- Host manager for VI-unlock in-game Scaleform GFx options menu. */
#ifndef VIU_MENU_HOST_H
#define VIU_MENU_HOST_H

#include "../config/config.h"
#include "../fsr3/fsr3_host.h"
#include "targets.h"

#include <stdint.h>

enum viu_menu_state {
    VIU_MENU_IDLE    = 0,
    VIU_MENU_WAIT    = 1,
    VIU_MENU_RUNNING = 2,
    VIU_MENU_ERROR   = 3,
};

void viu_menu_reset(void);
int  viu_menu_is_armed(void);
int  viu_menu_arm(uint32_t pid, long long start_us, uint64_t base,
                  const struct viu_game_target *t, const struct viu_config *cfg);
void viu_menu_mark_dirty(void);
void viu_menu_tick(uint32_t pid, long long start_us, uint64_t base,
                   const struct viu_game_target *t, struct viu_config *cfg,
                   const struct viu_fsr3_telemetry *telem,
                   int *out_cfg_changed);

#endif /* VIU_MENU_HOST_H */
