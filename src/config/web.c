/* web.c -- Lightweight single-thread HTTP server for VI-unlock FSR 3.1 UI. */
#include "web.h"
#include "../ps5/log.h"

#ifndef HOST_TEST
#include "../gen_ui_blob.h"
#else
static const uint8_t VIU_UI_HTML[] = "<html><body>VI-unlock</body></html>";
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

int viu_web_local_ip(char *buf, size_t cap) {
    int fd;
    struct sockaddr_in dst, loc;
    socklen_t len = sizeof(loc);

    if (!buf || cap < 16u)
        return -1;
    snprintf(buf, cap, "<PS5-IP>");
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(53);
    dst.sin_addr.s_addr = htonl(0x01010101u);
    if (connect(fd, (struct sockaddr *)&dst, sizeof(dst)) == 0 &&
        getsockname(fd, (struct sockaddr *)&loc, &len) == 0) {
        const char *ip = inet_ntoa(loc.sin_addr);
        if (ip && strcmp(ip, "0.0.0.0") != 0 && strcmp(ip, "127.0.0.1") != 0) {
            snprintf(buf, cap, "%s", ip);
            close(fd);
            return 0;
        }
    }
    close(fd);
    return -1;
}

int viu_web_open(uint16_t port) {
    struct sockaddr_in sa;
    int opt = 1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons(port);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(fd, 8) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void viu_web_close(int fd) {
    if (fd >= 0)
        close(fd);
}

static void send_all(int fd, const char *p, size_t n) {
    size_t sent = 0;
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    while (sent < n) {
        ssize_t r = send(fd, p + sent, n - sent, flags);
        if (r <= 0)
            break;
        sent += (size_t)r;
    }
}

static void send_http(int fd, const char *status, const char *ctype,
                      const char *body, size_t len) {
    char hdr[256];
    int hl = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        status, ctype, len);
    if (hl > 0) send_all(fd, hdr, (size_t)hl);
    if (body && len > 0u) send_all(fd, body, len);
}

static void apply_form(char *body, struct viu_config *cfg) {
    char *p = body;
    while (p && *p) {
        char *amp = strchr(p, '&');
        char *eq;
        if (amp) *amp = '\0';
        eq = strchr(p, '=');
        if (eq) {
            *eq = '\0';
            viu_config_set_kv(cfg, p, eq + 1);
        }
        p = amp ? (amp + 1) : NULL;
    }
}

static void handle_conn(int cfd, struct viu_runtime_view *view) {
    static char req[4096];
    char method[16] = {0}, path[128] = {0};
    struct timeval tv = { 1, 0 };
    ssize_t n;
    size_t total;
    char *hdr_end, *body;

    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    n = recv(cfd, req, sizeof(req) - 1u, 0);
    if (n <= 0)
        return;
    total = (size_t)n;
    req[total] = '\0';

    hdr_end = strstr(req, "\r\n\r\n");
    if (hdr_end) {
        size_t hdr_len = (size_t)(hdr_end + 4 - req);
        const char *cl = strstr(req, "Content-Length:");
        if (!cl) cl = strstr(req, "content-length:");
        size_t clen = (cl && cl < hdr_end) ? (size_t)strtoul(cl + 15, NULL, 10) : 0u;
        while (clen > 0u && (total - hdr_len) < clen && total < sizeof(req) - 1u) {
            ssize_t r = recv(cfd, req + total, sizeof(req) - 1u - total, 0);
            if (r <= 0) break;
            total += (size_t)r;
            req[total] = '\0';
        }
    }
    if (sscanf(req, "%15s %127s", method, path) != 2) {
        send_http(cfd, "400 Bad Request", "text/plain", "Bad Request", 11);
        return;
    }
    body = hdr_end ? (hdr_end + 4) : (req + total);

    if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
        send_http(cfd, "200 OK", "text/html; charset=utf-8",
                  (const char *)VIU_UI_HTML, sizeof(VIU_UI_HTML));
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
        char cfg_json[640], out[2048];
        viu_config_to_json(view->cfg, cfg_json, sizeof(cfg_json));
        int len = snprintf(out, sizeof(out),
            "{\"version\":\"%s\",\"attached\":%d,\"xom\":%d,\"pid\":%u,"
            "\"title_id\":\"%s\",\"game_ver\":\"%s\","
            "\"is_pro\":%d,\"model\":\"%s\",\"fw\":\"%s\",\"vrr\":%d,"
            "\"cpu_c\":%d,\"soc_c\":%d,"
            "\"fsr3\":{\"state\":%u,\"generator\":%u,\"mode\":%u,\"game_fps\":%u,\"gen_fps\":%u,"
            "\"shown_fps\":%u,\"hdr\":%u,\"ui_masks\":%u,\"hz120\":%u,"
            "\"upscaler_calls\":%u,\"fsr3_frames\":%u,\"warp_frames\":%u,\"mix_frames\":%u,"
            "\"fsr3_state\":%u,\"pack_state\":%u,\"pack_why\":%u,\"pack_frames\":%u,\"fail\":%u,\"msg\":\"%s\"},"
            "\"config\":%s}",
            VIU_VERSION, view->attached, view->xom_mode, view->pid,
            view->title_id, view->game_ver,
            view->sys->is_pro, view->sys->model, view->sys->fw_str, view->sys->vrr_on,
            view->sys->cpu_temp_c, view->sys->soc_temp_c,
            view->fsr3.state, view->fsr3.generator, view->fsr3.mode, view->fsr3.game_fps, view->fsr3.gen_fps,
            view->fsr3.shown_fps, view->fsr3.hdr_on, view->fsr3.ui_masks_on, view->fsr3.hz120_granted,
            view->fsr3.upscaler_calls, view->fsr3.fsr3_frames, view->fsr3.warp_frames, view->fsr3.mix_frames,
            view->fsr3.fsr3_state, view->fsr3.pack_state, view->fsr3.pack_why, view->fsr3.pack_frames,
            view->fsr3.fail_code,
            view->fsr3.status_msg[0] ? view->fsr3.status_msg : "",
            cfg_json);
        if (len > 0) {
            if ((size_t)len >= sizeof(out)) len = (int)sizeof(out) - 1;
            send_http(cfd, "200 OK", "application/json", out, (size_t)len);
        }
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/config") == 0) {
        apply_form(body, view->cfg);
        viu_config_save(view->cfg, VIU_CONFIG_PATH);
        if (view->on_cfg_updated)
            view->on_cfg_updated();
        send_http(cfd, "200 OK", "application/json", "{\"ok\":true}", 11);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/reset") == 0) {
        viu_config_defaults(view->cfg);
        viu_config_save(view->cfg, VIU_CONFIG_PATH);
        if (view->on_cfg_updated)
            view->on_cfg_updated();
        viu_log("INFO", "config reset to VI-unlock defaults");
        send_http(cfd, "200 OK", "application/json", "{\"ok\":true}", 11);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/notify") == 0) {
        viu_notify("VI-unlock v%s: Connection active!", VIU_VERSION);
        send_http(cfd, "200 OK", "application/json", "{\"ok\":true}", 11);
        return;
    }
    if (strcmp(method, "GET") == 0 &&
        (strcmp(path, "/api/log") == 0 || strncmp(path, "/api/log?", 9) == 0)) {
        int dl   = (strstr(path, "download=1") != NULL);
        int prev = (strstr(path, "prev=1") != NULL);
        const char *lpath = prev ? VIU_PREV_LOG_PATH : VIU_LOG_PATH;
        const char *fname = prev ? "vi-unlock-prev.log" : "vi-unlock.log";
        viu_log_flush();
        FILE *f = fopen(lpath, "rb");
        if (!f) {
            send_http(cfd, "200 OK", "text/plain; charset=utf-8",
                      prev ? "(no previous run log yet)\n" : "(no log yet)\n",
                      prev ? 27u : 13u);
            return;
        }
        static char buf[16384], clean[16384];
        size_t rn, i, out_n = 0;
        if (fseek(f, 0, SEEK_END) == 0) {
            long sz = ftell(f);
            fseek(f, sz > (long)(sizeof(buf) - 1u) ? (sz - (long)(sizeof(buf) - 1u)) : 0, SEEK_SET);
        }
        rn = fread(buf, 1, sizeof(buf) - 1u, f);
        fclose(f);
        for (i = 0; i < rn; i++) {
            if (buf[i] != '\0')
                clean[out_n++] = buf[i];
        }
        if (dl) {
            char hdr[320];
            int hl = snprintf(hdr, sizeof(hdr),
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: text/plain; charset=utf-8\r\n"
                "Content-Disposition: attachment; filename=\"%s\"\r\n"
                "Content-Length: %zu\r\n"
                "Cache-Control: no-store\r\n"
                "Connection: close\r\n\r\n", fname, out_n);
            if (hl > 0) send_all(cfd, hdr, (size_t)hl);
            if (out_n > 0u) send_all(cfd, clean, out_n);
        } else {
            send_http(cfd, "200 OK", "text/plain; charset=utf-8", clean, out_n);
        }
        return;
    }
    send_http(cfd, "404 Not Found", "text/plain", "Not Found", 9);
}

int viu_web_poll(int fd, struct viu_runtime_view *view, int timeout_ms) {
    fd_set rfds;
    struct timeval tv;
    int rc;

    if (fd < 0 || !view)
        return -1;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    tv.tv_sec  = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    rc = select(fd + 1, &rfds, NULL, NULL, &tv);
    if (rc > 0 && FD_ISSET(fd, &rfds)) {
        int cfd = accept(fd, NULL, NULL);
        if (cfd >= 0) {
            handle_conn(cfd, view);
            close(cfd);
        }
    }
    return 0;
}
