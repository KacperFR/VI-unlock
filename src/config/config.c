/* config.c -- Persistent key=value config loader, atomic saver & JSON serializer. */
#include "config.h"
#include "../ps5/log.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void viu_config_defaults(struct viu_config *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->fsr3_enabled    = 1u;
    cfg->fsr3_generator  = VIU_GEN_FSR3;
    cfg->fsr3_mode       = VIU_MODE_30_TO_60;
    cfg->fsr3_anti_ghost = 1u; /* Clean */
    cfg->fsr3_ui_masks   = 1u; /* Exact 4K UI Masks ON */
    cfg->fsr3_hud        = 0u; /* Auto */
    cfg->fsr3_scenes     = 0u; /* REAL */
    cfg->fsr3_anti_lag   = 0u;
    cfg->fsr3_vrr_pace   = 1u; /* Auto VRR */
    cfg->fsr3_queue      = 2u;
    cfg->fsr3_sharpen    = 40u;
    cfg->fsr3_color      = 0u;
    cfg->fsr3_hdr        = 0u; /* Auto */
    cfg->fsr3_overlay    = 0u; /* OFF by default */
    cfg->fsr3_hud_box    = 0u; /* Clean floating HUD (no box) */
    cfg->render_res      = 0u; /* Auto: 1080p on Base PS5, Stock on Pro */
    cfg->thermal_guard   = 1u; /* Warn if CPU >= 82C */
    cfg->fps             = 30u;
    cfg->motion_blur     = 0u;
    cfg->web_port        = VIU_DEFAULT_PORT;
}

const char *viu_generator_name(uint32_t generator) {
    return generator == VIU_GEN_MOTION ? "MOTION" : generator == VIU_GEN_LSFG4 ? "LSFG 4" : "FSR 3.1";
}

void viu_config_clamp(struct viu_config *cfg) {
    cfg->fsr3_enabled  = cfg->fsr3_enabled ? 1u : 0u;
    if (cfg->fsr3_generator > VIU_GEN_LSFG4) cfg->fsr3_generator = VIU_GEN_FSR3;
    if (cfg->fsr3_mode > VIU_MODE_UNLOCKED) cfg->fsr3_mode = VIU_MODE_30_TO_60;
    if (cfg->fsr3_anti_ghost > 2u) cfg->fsr3_anti_ghost = 1u;
    if (cfg->fsr3_ui_masks > 2u)   cfg->fsr3_ui_masks = 1u;
    if (cfg->fsr3_hud > 2u)        cfg->fsr3_hud = 0u;
    if (cfg->fsr3_scenes > 2u)     cfg->fsr3_scenes = 0u;
    cfg->fsr3_anti_lag = cfg->fsr3_anti_lag ? 1u : 0u;
    if (cfg->fsr3_vrr_pace > 2u)   cfg->fsr3_vrr_pace = 1u;
    if (cfg->fsr3_queue < 1u)      cfg->fsr3_queue = 1u;
    if (cfg->fsr3_queue > 4u)      cfg->fsr3_queue = 4u;
    if (cfg->fsr3_sharpen > 100u)  cfg->fsr3_sharpen = 100u;
    if (cfg->fsr3_color > 3u)      cfg->fsr3_color = 0u;
    if (cfg->fsr3_hdr > 2u)        cfg->fsr3_hdr = 0u;
    if (cfg->fsr3_overlay > 3u)    cfg->fsr3_overlay = 0u;
    if (cfg->fsr3_hud_box > 100u)  cfg->fsr3_hud_box = 100u;
    if (cfg->render_res > 4u)      cfg->render_res = 0u;
    cfg->thermal_guard = cfg->thermal_guard ? 1u : 0u;
    if (cfg->fps < 30u)            cfg->fps = 30u;
    if (cfg->fps > 120u)           cfg->fps = 120u;
    cfg->motion_blur = cfg->motion_blur ? 1u : 0u;
    if (cfg->web_port < 1024u || cfg->web_port > 65535u)
        cfg->web_port = VIU_DEFAULT_PORT;
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0u && isspace((unsigned char)s[n - 1u])) s[--n] = '\0';
    return s;
}

int viu_config_set_kv(struct viu_config *cfg, const char *key, const char *val) {
    char *end = NULL;
    unsigned long v;

    if (!cfg || !key || !val || !*val || val[0] == '-')
        return -1;
    errno = 0;
    v = strtoul(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0' || v > 0xfffffffful)
        return -1;

    if      (strcmp(key, "fsr3_enabled") == 0)    cfg->fsr3_enabled = (uint32_t)v;
    else if (strcmp(key, "fsr3_generator") == 0 ||
             strcmp(key, "generator") == 0)       cfg->fsr3_generator = (uint32_t)v;
    else if (strcmp(key, "fsr3_mode") == 0)       cfg->fsr3_mode = (uint32_t)v;
    else if (strcmp(key, "fsr3_anti_ghost") == 0) cfg->fsr3_anti_ghost = (uint32_t)v;
    else if (strcmp(key, "fsr3_ui_masks") == 0)   cfg->fsr3_ui_masks = (uint32_t)v;
    else if (strcmp(key, "fsr3_hud") == 0)        cfg->fsr3_hud = (uint32_t)v;
    else if (strcmp(key, "fsr3_scenes") == 0)     cfg->fsr3_scenes = (uint32_t)v;
    else if (strcmp(key, "fsr3_anti_lag") == 0)   cfg->fsr3_anti_lag = (uint32_t)v;
    else if (strcmp(key, "fsr3_vrr_pace") == 0)   cfg->fsr3_vrr_pace = (uint32_t)v;
    else if (strcmp(key, "fsr3_queue") == 0)      cfg->fsr3_queue = (uint32_t)v;
    else if (strcmp(key, "fsr3_sharpen") == 0)    cfg->fsr3_sharpen = (uint32_t)v;
    else if (strcmp(key, "fsr3_color") == 0)      cfg->fsr3_color = (uint32_t)v;
    else if (strcmp(key, "fsr3_hdr") == 0)        cfg->fsr3_hdr = (uint32_t)v;
    else if (strcmp(key, "fsr3_overlay") == 0)    cfg->fsr3_overlay = (uint32_t)v;
    else if (strcmp(key, "fsr3_hud_box") == 0)    cfg->fsr3_hud_box = (uint32_t)v;
    else if (strcmp(key, "render_res") == 0)      cfg->render_res = (uint32_t)v;
    else if (strcmp(key, "thermal_guard") == 0)   cfg->thermal_guard = (uint32_t)v;
    else if (strcmp(key, "fps") == 0)             cfg->fps = (uint32_t)v;
    else if (strcmp(key, "motion_blur") == 0)     cfg->motion_blur = (uint32_t)v;
    else if (strcmp(key, "web_port") == 0)        cfg->web_port = (uint32_t)v;
    else return -1;

    viu_config_clamp(cfg);
    return 0;
}

int viu_config_load(struct viu_config *cfg, const char *path) {
    char line[256];
    FILE *f;

    viu_config_defaults(cfg);
    if (!path)
        return -1;
    f = fopen(path, "r");
    if (!f)
        return -1;
    while (fgets(line, sizeof(line), f)) {
        char *hash = strchr(line, '#');
        char *eq;
        if (hash) *hash = '\0';
        eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        viu_config_set_kv(cfg, trim(line), trim(eq + 1));
    }
    fclose(f);
    viu_config_clamp(cfg);
    return 0;
}

int viu_config_save(const struct viu_config *cfg, const char *path) {
    char tmp[256];
    FILE *f;

    if (!cfg || !path)
        return -1;
    mkdir(VIU_DATA_DIR, 0777);
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp))
        return -1;
    f = fopen(tmp, "w");
    if (!f)
        return -1;
    fprintf(f,
        "fsr3_enabled=%u\n"
        "fsr3_generator=%u\n"
        "fsr3_mode=%u\n"
        "fsr3_anti_ghost=%u\n"
        "fsr3_ui_masks=%u\n"
        "fsr3_hud=%u\n"
        "fsr3_scenes=%u\n"
        "fsr3_anti_lag=%u\n"
        "fsr3_vrr_pace=%u\n"
        "fsr3_queue=%u\n"
        "fsr3_sharpen=%u\n"
        "fsr3_color=%u\n"
        "fsr3_hdr=%u\n"
        "fsr3_overlay=%u\n"
        "fsr3_hud_box=%u\n"
        "render_res=%u\n"
        "thermal_guard=%u\n"
        "fps=%u\n"
        "motion_blur=%u\n"
        "web_port=%u\n",
        cfg->fsr3_enabled, cfg->fsr3_generator, cfg->fsr3_mode, cfg->fsr3_anti_ghost,
        cfg->fsr3_ui_masks, cfg->fsr3_hud, cfg->fsr3_scenes,
        cfg->fsr3_anti_lag, cfg->fsr3_vrr_pace, cfg->fsr3_queue,
        cfg->fsr3_sharpen, cfg->fsr3_color, cfg->fsr3_hdr,
        cfg->fsr3_overlay, cfg->fsr3_hud_box, cfg->render_res, cfg->thermal_guard, cfg->fps, cfg->motion_blur, cfg->web_port);
    if (ferror(f) || fflush(f) != 0) {
        fclose(f);
        unlink(tmp);
        return -1;
    }
    fsync(fileno(f));
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    chmod(path, 0666);
    return 0;
}

int viu_config_to_json(const struct viu_config *cfg, char *buf, size_t cap) {
    return snprintf(buf, cap,
        "{\"fsr3_enabled\":%u,\"fsr3_generator\":%u,\"fsr3_mode\":%u,\"fsr3_anti_ghost\":%u,"
        "\"fsr3_ui_masks\":%u,\"fsr3_hud\":%u,\"fsr3_scenes\":%u,"
        "\"fsr3_anti_lag\":%u,\"fsr3_vrr_pace\":%u,\"fsr3_queue\":%u,"
        "\"fsr3_sharpen\":%u,\"fsr3_color\":%u,\"fsr3_hdr\":%u,"
        "\"fsr3_overlay\":%u,\"fsr3_hud_box\":%u,\"render_res\":%u,\"thermal_guard\":%u,\"fps\":%u,\"motion_blur\":%u,\"web_port\":%u}",
        cfg->fsr3_enabled, cfg->fsr3_generator, cfg->fsr3_mode, cfg->fsr3_anti_ghost,
        cfg->fsr3_ui_masks, cfg->fsr3_hud, cfg->fsr3_scenes,
        cfg->fsr3_anti_lag, cfg->fsr3_vrr_pace, cfg->fsr3_queue,
        cfg->fsr3_sharpen, cfg->fsr3_color, cfg->fsr3_hdr,
        cfg->fsr3_overlay, cfg->fsr3_hud_box, cfg->render_res, cfg->thermal_guard, cfg->fps, cfg->motion_blur, cfg->web_port);
}
