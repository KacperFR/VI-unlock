/* log.c -- Timestamped logging & PS5 notification helper for VI-unlock. */
#include "log.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef HOST_TEST
typedef struct {
    int type;
    int req_id;
    int priority;
    int msg_id;
    int target_id;
    int user_id;
    int unk1;
    int unk2;
    int app_id;
    int error_num;
    int unk3;
    unsigned char use_icon_image_uri;
    char message[1024];
    char icon_uri[1024];
    char unk[1024];
} viu_notify_req_t;

extern int sceKernelSendNotificationRequest(int device, viu_notify_req_t *req,
                                            size_t size, int blocking);
#endif

static FILE *g_log_fp = NULL;
static uint64_t g_boot_ms = 0;

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

unsigned long viu_uptime_ms(void) {
    uint64_t now = mono_ms();
    if (!g_boot_ms)
        g_boot_ms = now;
    return (unsigned long)(now - g_boot_ms);
}

void viu_log_open(void) {
    g_boot_ms = mono_ms();
#ifndef HOST_TEST
    mkdir(VIU_DATA_DIR, 0777);
    chmod(VIU_DATA_DIR, 0777);
    /* Keep the previous run's log on disk for bug reports */
    rename(VIU_LOG_PATH, VIU_PREV_LOG_PATH);
    int fd = open(VIU_LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666);
    if (fd >= 0) {
        g_log_fp = fdopen(fd, "a");
        if (g_log_fp) {
            setvbuf(g_log_fp, NULL, _IOLBF, 0);
            chmod(VIU_LOG_PATH, 0666);
        } else {
            close(fd);
        }
    }
#endif
}

void viu_log_flush(void) {
    if (g_log_fp)
        fflush(g_log_fp);
}

void viu_log_close(void) {
    if (g_log_fp) {
        fclose(g_log_fp);
        g_log_fp = NULL;
    }
}

void viu_log(const char *tag, const char *fmt, ...) {
    char msg[768];
    va_list ap;
    unsigned long ms = viu_uptime_ms();

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    if (g_log_fp) {
        fprintf(g_log_fp, "[%4lu.%03lu] %-4s %s\n", ms / 1000ul, ms % 1000ul,
                tag ? tag : "INFO", msg);
    }
#ifdef HOST_TEST
    (void)ms;
#endif
}

void viu_notify(const char *fmt, ...) {
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);

    viu_log("NOTE", "%s", text);
#ifndef HOST_TEST
    viu_notify_req_t req;
    memset(&req, 0, sizeof(req));
    req.type = 0;
    req.target_id = -1;
    snprintf(req.message, sizeof(req.message), "%s", text);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
#endif
}
