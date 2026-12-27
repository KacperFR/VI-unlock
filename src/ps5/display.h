/* display.h -- Console model, firmware, thermal & HDMI VRR detection for VI-unlock. */
#ifndef VIU_DISPLAY_H
#define VIU_DISPLAY_H

#include <stdint.h>

struct viu_sys_info {
    int      is_pro;
    uint32_t fw_ver;
    char     fw_str[16];
    char     model[32];
    int      vrr_on;      /* -1 unknown, 0 off, 1 on */
    int      cpu_temp_c;
    int      soc_temp_c;
};

void viu_sys_probe(struct viu_sys_info *info);
void viu_sys_refresh_temps(struct viu_sys_info *info);

#endif /* VIU_DISPLAY_H */
