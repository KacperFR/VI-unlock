/* log.h -- Timestamped file logging & PS5 on-screen notifications for VI-unlock. */
#ifndef VIU_LOG_H
#define VIU_LOG_H

#include <stddef.h>

#define VIU_DATA_DIR      "/data/vi-unlock"
#define VIU_LOG_PATH      "/data/vi-unlock/vi-unlock.log"
#define VIU_PREV_LOG_PATH "/data/vi-unlock/vi-unlock-prev.log"

void viu_log_open(void);
void viu_log_flush(void);
void viu_log_close(void);
void viu_log(const char *tag, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void viu_notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
unsigned long viu_uptime_ms(void);

#endif /* VIU_LOG_H */
