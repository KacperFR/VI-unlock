/* web.h -- Minimalist companion HTTP server for VI-unlock (port 6170). */
#ifndef VIU_WEB_H
#define VIU_WEB_H

#include "config.h"
#include "../fsr3/fsr3_host.h"
#include "../ps5/display.h"

#include <stddef.h>
#include <stdint.h>

struct viu_runtime_view {
    struct viu_config         *cfg;
    struct viu_sys_info       *sys;
    struct viu_fsr3_telemetry  fsr3;
    int                        attached;
    int                        xom_mode;
    uint32_t                   pid;
    char                       title_id[16];
    char                       game_ver[24];
    void (*on_cfg_updated)(void);
};

int  viu_web_local_ip(char *buf, size_t cap);
int  viu_web_open(uint16_t port);
void viu_web_close(int fd);
int  viu_web_poll(int fd, struct viu_runtime_view *view, int timeout_ms);

#endif /* VIU_WEB_H */
