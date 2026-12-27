/* tile.c -- PS5 Media tab web-app shortcut registration (VIUL00001). */
#include "tile.h"
#include "log.h"

#include <stdio.h>
#include <string.h>

#ifdef HOST_TEST
void viu_tile_register(uint16_t web_port) {
    (void)web_port;
}
#else
#include <ps5/kernel.h>
#include <sys/stat.h>
#include "../gen_icon_blob.h"

/* Only reference symbols exported directly by libSceAppInstUtil.sprx;
 * sceAppInstUtilAppInstallTitleDir is resolved at runtime via NID "Wudg3Xe3heE". */
extern int sceAppInstUtilInitialize(void);
extern int sceAppInstUtilAppInstallAll(void *);

typedef int (*fn_install_dir_t)(const char *title_id, const char *install_path, void *reserved);

static int write_all_file(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    size_t w;
    if (!f)
        return -1;
    w = (len > 0u) ? fwrite(data, 1u, len, f) : 0u;
    if (fclose(f) != 0 || w != len)
        return -1;
    chmod(path, 0666);
    return 0;
}

void viu_tile_register(uint16_t web_port) {
    const char *dir_app   = "/user/app/" VIU_TILE_ID;
    const char *dir_sys   = "/user/app/" VIU_TILE_ID "/sce_sys";
    const char *path_json = "/user/app/" VIU_TILE_ID "/sce_sys/param.json";
    const char *path_icon = "/user/app/" VIU_TILE_ID "/sce_sys/icon0.png";
    char param[512];
    int n, rc;
    uint32_t handle = 0;
    fn_install_dir_t fn_dir = NULL;

    n = snprintf(param, sizeof(param),
        "{\n"
        "  \"applicationCategoryType\": 65536,\n"
        "  \"titleId\": \"" VIU_TILE_ID "\",\n"
        "  \"deeplinkUri\": \"http://127.0.0.1:%u/\",\n"
        "  \"localizedParameters\": {\n"
        "    \"defaultLanguage\": \"en-US\",\n"
        "    \"en-US\": {\n"
        "      \"titleName\": \"VI-unlock\"\n"
        "    }\n"
        "  }\n"
        "}\n",
        (unsigned)web_port);
    if (n <= 0 || (size_t)n >= sizeof(param))
        return;

    /* Skip reinstall if our param.json and icon0.png are already registered and up-to-date */
    {
        struct stat st_meta, st_icon;
        FILE *ef = fopen(path_json, "rb");
        if (ef) {
            char cur[512];
            size_t rn = fread(cur, 1u, sizeof(cur), ef);
            fclose(ef);
            if (rn == (size_t)n && memcmp(cur, param, rn) == 0 &&
                stat(path_icon, &st_icon) == 0 && (size_t)st_icon.st_size == sizeof(VIU_ICON_PNG) &&
                stat("/user/appmeta/" VIU_TILE_ID "/param.json", &st_meta) == 0) {
                viu_log("INFO", "tile: %s already registered in Media tab", VIU_TILE_ID);
                return;
            }
        }
    }

    rc = sceAppInstUtilInitialize();
    if (rc != 0) {
        viu_log("WARN", "tile: sceAppInstUtilInitialize rc=0x%08x", (unsigned)rc);
        return;
    }

    mkdir("/user/app", 0700);
    mkdir(dir_app, 0755);
    mkdir(dir_sys, 0755);
    if (write_all_file(path_json, param, (size_t)n) != 0 ||
        write_all_file(path_icon, VIU_ICON_PNG, sizeof(VIU_ICON_PNG)) != 0) {
        viu_log("WARN", "tile: failed writing %s assets", VIU_TILE_ID);
        return;
    }

    if (kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &handle) == 0)
        fn_dir = (fn_install_dir_t)kernel_dynlib_resolve(-1, handle, "Wudg3Xe3heE");

    rc = fn_dir ? fn_dir(VIU_TILE_ID, "/user/app/", NULL) : sceAppInstUtilAppInstallAll(NULL);
    viu_log("INFO", "tile: registered %s in Media tab (rc=0x%08x)", VIU_TILE_ID, (unsigned)rc);
}
#endif
