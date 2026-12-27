/* unlocker.h -- GTA VI main pool reservation & live FPS / Motion Blur controls. */
#ifndef VIU_UNLOCKER_H
#define VIU_UNLOCKER_H

#include "targets.h"
#include "../config/config.h"

#include <stdint.h>

/* Reserve 1024 MB from GTA VI's main pool for FSR 3.1 swapchain & GPU buffers. */
int viu_unlock_reserve_pool(uint32_t pid, uint64_t base, const struct viu_game_target *t);

/* Patch TAA2U internal render resolution scale (must run at early boot while held). */
int viu_unlock_apply_render_scale(uint32_t pid, uint64_t base,
                                  const struct viu_game_target *t,
                                  const struct viu_config *cfg,
                                  int is_pro);

/* Apply live RW globals (base FPS pacing, fwTimer floor, motion blur OFF). */
int viu_unlock_apply_live(uint32_t pid, uint64_t base,
                          const struct viu_game_target *t,
                          const struct viu_config *cfg,
                          int hz120_granted);

#endif /* VIU_UNLOCKER_H */
