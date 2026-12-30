/* main.c -- VI-unlock PS5 daemon: GTA VI AMD FSR 3.1 Frame Generation.
 * GPL-3.0 — Copyright (c) 2026 KacperFR. */
#include "config/config.h"
#include "config/web.h"
#include "fsr3/fsr3_host.h"
#include "game/menu_host.h"
#include "game/targets.h"
#include "game/unlocker.h"
#include "ps5/display.h"
#include "ps5/log.h"
#include "ps5/proc.h"
#include "ps5/ptwalk.h"
#include "ps5/tile.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define VIU_LOCK_PORT 47971u
#define VIU_PID_PATH  "/data/vi-unlock/vi-unlock.pid"

static struct viu_config       g_cfg;
static struct viu_sys_info     g_sys;
static struct viu_runtime_view g_view;
static struct viu_proc_info    g_proc;
static const struct viu_game_target *g_target = NULL;
static int                     g_hz120 = 0;
static int                     g_menu_tried = 0;
static volatile sig_atomic_t   g_quit = 0;

static void on_sig(int sig) {
    (void)sig;
    g_quit = 1;
}

static void kill_stale_pid_file(void) {
    FILE *f = fopen(VIU_PID_PATH, "r");
    unsigned long old_pid = 0;
    if (!f)
        return;
    if (fscanf(f, "%lu", &old_pid) == 1 && old_pid > 1ul && (pid_t)old_pid != getpid()) {
        kill((pid_t)old_pid, SIGTERM);
        usleep(150000);
        kill((pid_t)old_pid, SIGKILL);
        usleep(100000);
    }
    fclose(f);
}

static void write_pid_file(void) {
    FILE *f = fopen(VIU_PID_PATH, "w");
    if (f) {
        fprintf(f, "%d\n", (int)getpid());
        fclose(f);
    }
}

static int acquire_single_instance_lock(void) {
    struct sockaddr_in sa;
    int fd, tries;

    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons(VIU_LOCK_PORT);

    for (tries = 0; tries < 6; tries++) {
        fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0)
            return -1;
        if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
            fcntl(fd, F_SETFL, O_NONBLOCK);
            return fd;
        }
        sendto(fd, "STOP", 4, 0, (struct sockaddr *)&sa, sizeof(sa));
        close(fd);
        usleep(100000);
    }

    /* Old instance did not respond to STOP (hung): force-terminate via PID file and retry */
    kill_stale_pid_file();
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0) {
        int opt = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
            fcntl(fd, F_SETFL, O_NONBLOCK);
            return fd;
        }
        close(fd);
    }
    return -1;
}

static void check_lock_stop(int lock_fd) {
    char buf[16];
    if (lock_fd >= 0 && recv(lock_fd, buf, sizeof(buf), 0) >= 4 && memcmp(buf, "STOP", 4) == 0) {
        viu_log("INFO", "received STOP from newer VI-unlock instance; exiting");
        g_quit = 1;
    }
}

static void on_web_cfg_updated(void) {
    if (g_view.attached && g_target) {
        viu_unlock_apply_live(g_proc.pid, g_proc.eboot_base, g_target, &g_cfg, g_hz120);
        if (!g_view.xom_mode) {
            viu_fsr3_mark_dirty(&g_cfg);
            viu_menu_mark_dirty();
        }
    }
}

static void detach_session(void) {
    if (g_view.attached)
        viu_log("INFO", "session: GTA VI pid %u exited", g_proc.pid);
    viu_menu_reset();
    viu_fsr3_reset();
    viu_vma_reset_caves();
    viu_pt_reset_cache();
    g_target = NULL;
    g_hz120 = 0;
    g_menu_tried = 0;
    memset(&g_proc, 0, sizeof(g_proc));
    g_view.attached = 0;
    g_view.xom_mode = 0;
    g_view.pid = 0;
    g_view.title_id[0] = '\0';
    g_view.game_ver[0] = '\0';
    memset(&g_view.fsr3, 0, sizeof(g_view.fsr3));
}

static void attach_session(const struct viu_proc_info *pi) {
    static uint32_t s_bad_pid = 0;
    int xom = 0, pool_ok = 0;
    const struct viu_game_target *t;

    if (s_bad_pid == pi->pid)
        return;

    g_proc = *pi;
    g_hz120 = 0;
    g_menu_tried = 0;
    viu_pt_reset_cache();
    viu_vma_reset_caves();
    viu_menu_reset();
    viu_fsr3_reset();

    int held = viu_proc_hold(pi->pid, pi->start_us);
    t = viu_target_detect(pi->pid, pi->eboot_base, &xom);
    if (!t) {
        if (held) viu_proc_resume(pi->pid);
        s_bad_pid = pi->pid;
        viu_log("WARN", "session: unsupported GTA VI eboot (pid=%u base=0x%llx)",
                pi->pid, (unsigned long long)pi->eboot_base);
        return;
    }
    s_bad_pid = 0;

    g_target = t;
    g_view.attached = 1;
    g_view.xom_mode = xom;
    g_view.pid = pi->pid;
    snprintf(g_view.title_id, sizeof(g_view.title_id), "%s", pi->title_id);
    snprintf(g_view.game_ver, sizeof(g_view.game_ver), "%s", t->version_name);

    if (xom) {
        if (held) viu_proc_resume(pi->pid);
        viu_unlock_apply_live(pi->pid, pi->eboot_base, t, &g_cfg, 0);
        viu_notify("VI-unlock v%s (XOM Data-Only): %s %s (%u FPS; FSR 3.1 needs FSELF)",
                   VIU_VERSION, pi->title_id, t->version_name, g_cfg.fps);
        return;
    }

    if (g_cfg.fsr3_enabled)
        pool_ok = viu_unlock_reserve_pool(pi->pid, pi->eboot_base, t);
    viu_unlock_apply_render_scale(pi->pid, pi->eboot_base, t, &g_cfg, g_sys.is_pro);
    viu_unlock_apply_live(pi->pid, pi->eboot_base, t, &g_cfg, 0);
    if (held) viu_proc_resume(pi->pid);

    int armed = 0;
    if (g_cfg.fsr3_enabled)
        armed = viu_fsr3_arm(pi->pid, pi->start_us, pi->eboot_base, t, &g_cfg, g_sys.is_pro, pool_ok);

    if (armed) {
        const char *gen_name = (g_cfg.fsr3_generator == VIU_GEN_MOTION) ? "MOTION" : "AMD FSR 3.1";
        viu_notify("VI-unlock v%s attached to %s (%s)\n%s: Armed",
                   VIU_VERSION, pi->title_id, t->version_name, gen_name);
    } else if (g_cfg.fsr3_enabled) {
        viu_notify("VI-unlock v%s: Frame Gen failed to arm.\nPlease restart GTA VI once — if it keeps happening, open a GitHub issue with /data/vi-unlock/vi-unlock.log",
                   VIU_VERSION);
    } else {
        viu_notify("VI-unlock v%s attached to %s (%s)\nFrame Gen: OFF",
                   VIU_VERSION, pi->title_id, t->version_name);
        g_menu_tried = 1;
        viu_menu_arm(pi->pid, pi->start_us, pi->eboot_base, t, &g_cfg);
    }
    viu_log_flush();
}

int main(void) {
    char ip[32];
    int lock_fd, web_fd;
    unsigned long last_temp_ms = 0, last_therm_warn_ms = 0;

    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);

    /* Stop any older instance BEFORE rotating/opening the log so it cannot write sparse holes */
    lock_fd = acquire_single_instance_lock();
    viu_log_open();
    write_pid_file();

    viu_sys_probe(&g_sys);
    if (viu_config_load(&g_cfg, VIU_CONFIG_PATH) != 0)
        viu_config_save(&g_cfg, VIU_CONFIG_PATH);

    memset(&g_view, 0, sizeof(g_view));
    g_view.cfg = &g_cfg;
    g_view.sys = &g_sys;
    g_view.on_cfg_updated = on_web_cfg_updated;

    web_fd = viu_web_open((uint16_t)g_cfg.web_port);
    viu_web_local_ip(ip, sizeof(ip));
    viu_log("OK", "VI-unlock v%s started (%s FW %s, web http://%s:%u)",
            VIU_VERSION, g_sys.model, g_sys.fw_str, ip, g_cfg.web_port);
    viu_tile_register((uint16_t)g_cfg.web_port);
    viu_notify("VI-unlock v%s (FSR 3.1 / MOTION)\nMedia tab: VI-unlock | http://%s:%u",
               VIU_VERSION, ip, g_cfg.web_port);
    viu_log_flush();

    while (!g_quit) {
        unsigned long now = viu_uptime_ms();
        check_lock_stop(lock_fd);
        if (g_quit)
            break;

        if (!g_view.attached) {
            struct viu_proc_info pi;
            if (viu_proc_find_gtavi(&pi))
                attach_session(&pi);
        } else if (!viu_proc_alive(g_proc.pid, g_proc.start_us)) {
            detach_session();
        } else if (!g_view.xom_mode && g_target) {
            int hz_chg = 0, hz_val = 0, menu_chg = 0;
            viu_fsr3_tick(g_proc.pid, g_proc.start_us, g_proc.eboot_base,
                          g_target, &g_cfg, g_sys.cpu_temp_c, g_sys.soc_temp_c,
                          &hz_chg, &hz_val);
            viu_fsr3_get_telemetry(&g_view.fsr3);
            if (hz_chg) {
                g_hz120 = hz_val;
                viu_unlock_apply_live(g_proc.pid, g_proc.eboot_base, g_target, &g_cfg, g_hz120);
            }
            if (!g_menu_tried &&
                (!g_cfg.fsr3_enabled ||
                 g_view.fsr3.state == VIU_FSR3_RUNNING ||
                 g_view.fsr3.state == VIU_FSR3_ERROR)) {
                g_menu_tried = 1;
                viu_menu_arm(g_proc.pid, g_proc.start_us, g_proc.eboot_base, g_target, &g_cfg);
            }
            viu_menu_tick(g_proc.pid, g_proc.start_us, g_proc.eboot_base,
                          g_target, &g_cfg, &g_view.fsr3, &menu_chg);
            if (menu_chg) {
                viu_unlock_apply_live(g_proc.pid, g_proc.eboot_base, g_target, &g_cfg, g_hz120);
                viu_fsr3_mark_dirty(&g_cfg);
            }
        }

        if (now - last_temp_ms >= 3000ul) {
            viu_sys_refresh_temps(&g_sys);
            last_temp_ms = now;
            if (g_cfg.thermal_guard && g_sys.cpu_temp_c >= 82 &&
                (last_therm_warn_ms == 0ul || now - last_therm_warn_ms >= 120000ul)) {
                last_therm_warn_ms = now;
                viu_notify("VI-unlock Thermal Guard: PS5 CPU at %dC (SoC %dC)",
                           g_sys.cpu_temp_c, g_sys.soc_temp_c);
            }
        }

        if (web_fd >= 0)
            viu_web_poll(web_fd, &g_view, 50);
        else
            usleep(50000);
    }

    viu_web_close(web_fd);
    close(lock_fd);
    viu_log_close();
    return 0;
}
