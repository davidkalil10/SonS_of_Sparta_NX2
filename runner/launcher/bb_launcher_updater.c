// SPDX-License-Identifier: GPL-2.0-or-later
// In-launcher GitHub Releases auto-updater (Beta / Official channels) for SonS_of_Sparta_NX2.
// Downloads version.txt and sons-of-sparta-nx2.nro over HTTPS (mbedTLS + Switch 2 sockets),
// validates the NRO0 header, replaces the installed NRO atomically, and relaunches via envSetNextLoad.
#include "bb_launcher_updater.h"

#include <switch.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define UPDATER_REPO "davidkalil10/SonS_of_Sparta_NX2"
#define UPDATER_NRO_PATH "sdmc:/switch/sons-of-sparta-nx2/sons-of-sparta-nx2.nro"
#define UPDATER_TMP_PATH "sdmc:/switch/sons-of-sparta-nx2/sons-of-sparta-nx2.nro.tmp"

enum {
    UPD_IDLE = 0,
    UPD_WORKING,
    UPD_UP_TO_DATE,
    UPD_INSTALLED,
    UPD_FAILED,
};

static BbLauncher *g_menu;
static char g_config_path[512];
static char g_current_ver[64];
static void (*g_report)(const char *format, ...);

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_thread;
static int g_thread_live;
static int g_worker_done;
static int g_cancel;
static int g_phase;
static unsigned g_serial;
static unsigned g_seen;
static int g_notice_open;
static int g_relaunch;

static char g_status_text[192];
static char g_status_detail[256];
static char g_notice_text[192];
static char g_notice_detail[256];
static char g_cur_shown[64];

static void say(const char *fmt, ...)
{
    if (!g_report) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    g_report("%s", line);
}

static void set_status(int phase, const char *text, const char *detail)
{
    pthread_mutex_lock(&g_lock);
    g_phase = phase;
    snprintf(g_status_text, sizeof(g_status_text), "%s", text ? text : "");
    snprintf(g_status_detail, sizeof(g_status_detail), "%s", detail ? detail : "");
    ++g_serial;
    pthread_mutex_unlock(&g_lock);
}

static int is_cancelled(void)
{
    pthread_mutex_lock(&g_lock);
    const int c = g_cancel;
    pthread_mutex_unlock(&g_lock);
    return c;
}

static int parse_https_url(const char *url, char *host, size_t host_sz, char *port, size_t port_sz,
                           char *path, size_t path_sz)
{
    if (!url || strncmp(url, "https://", 8) != 0) return -1;
    const char *p = url + 8;
    const char *slash = strchr(p, '/');
    const char *host_end = slash ? slash : p + strlen(p);
    const char *colon = memchr(p, ':', (size_t)(host_end - p));
    if (colon) {
        size_t hlen = (size_t)(colon - p);
        size_t plen = (size_t)(host_end - (colon + 1));
        if (!hlen || hlen >= host_sz || !plen || plen >= port_sz) return -1;
        memcpy(host, p, hlen);
        host[hlen] = '\0';
        memcpy(port, colon + 1, plen);
        port[plen] = '\0';
    } else {
        size_t hlen = (size_t)(host_end - p);
        if (!hlen || hlen >= host_sz) return -1;
        memcpy(host, p, hlen);
        host[hlen] = '\0';
        snprintf(port, port_sz, "443");
    }
    if (slash) snprintf(path, path_sz, "%s", slash);
    else snprintf(path, path_sz, "/");
    return 0;
}

static int has_substr_ci(const char *hay, const char *needle)
{
    size_t nlen = strlen(needle);
    if (!nlen) return 1;
    for (; *hay; ++hay) {
        if (strncasecmp(hay, needle, nlen) == 0) return 1;
    }
    return 0;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    const int fd = *(const int *)ctx;
    ssize_t r = send(fd, buf, len, 0);
    if (r < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        return -1;
    }
    return (int)r;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    const int fd = *(const int *)ctx;
    ssize_t r = recv(fd, buf, len, 0);
    if (r < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_READ;
        return -1;
    }
    return (int)r;
}

static int tcp_connect(const char *host, const char *port)
{
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return -1;
    int fd = -1;
    for (struct addrinfo *p = res; p; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

// Performs an HTTPS GET following up to 6 redirects.
// If out_file != NULL, streams the body to out_file and reports download progress.
// Otherwise writes up to buf_cap-1 bytes into out_buf (null-terminated).
static int https_get(const char *initial_url, FILE *out_file, char *out_buf, size_t buf_cap,
                     size_t *out_bytes, char *err, size_t err_sz)
{
    char url[1024];
    snprintf(url, sizeof(url), "%s", initial_url);

    for (int hop = 0; hop < 6; ++hop) {
        if (is_cancelled()) {
            snprintf(err, err_sz, "Cancelled");
            return -1;
        }
        char host[256], port[16], path[768];
        if (parse_https_url(url, host, sizeof(host), port, sizeof(port), path, sizeof(path))) {
            snprintf(err, err_sz, "Unsupported URL");
            return -1;
        }

        int sock_fd = -1;
        mbedtls_ssl_context ssl;
        mbedtls_ssl_config conf;
        mbedtls_entropy_context entropy;
        mbedtls_ctr_drbg_context drbg;

        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_config_init(&conf);
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);

        int rc = -1;
        int status_code = 0;
        char redirect[1024] = "";

        if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                  (const unsigned char *)"sos-upd", 7) != 0) {
            snprintf(err, err_sz, "TLS RNG seed failed");
            goto cleanup;
        }
        sock_fd = tcp_connect(host, port);
        if (sock_fd < 0) {
            snprintf(err, err_sz, "Cannot connect to %s", host);
            goto cleanup;
        }
        if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_STREAM,
                                        MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
            snprintf(err, err_sz, "TLS config failed");
            goto cleanup;
        }
        mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
        if (mbedtls_ssl_setup(&ssl, &conf) != 0 ||
            mbedtls_ssl_set_hostname(&ssl, host) != 0) {
            snprintf(err, err_sz, "TLS setup failed");
            goto cleanup;
        }
        mbedtls_ssl_set_bio(&ssl, &sock_fd, bio_send, bio_recv, NULL);

        int hs;
        while ((hs = mbedtls_ssl_handshake(&ssl)) != 0) {
            if (hs != MBEDTLS_ERR_SSL_WANT_READ && hs != MBEDTLS_ERR_SSL_WANT_WRITE) {
                snprintf(err, err_sz, "TLS handshake failed (-0x%x)", (unsigned)-hs);
                goto cleanup;
            }
        }

        char req[1280];
        int req_len = snprintf(req, sizeof(req),
                               "GET %s HTTP/1.1\r\n"
                               "Host: %s\r\n"
                               "User-Agent: SonS_of_Sparta_NX2/%s\r\n"
                               "Accept: */*\r\n"
                               "Connection: close\r\n\r\n",
                               path, host, g_current_ver[0] ? g_current_ver : "dev");
        int sent = 0;
        while (sent < req_len) {
            int w = mbedtls_ssl_write(&ssl, (const unsigned char *)req + sent, (size_t)(req_len - sent));
            if (w == MBEDTLS_ERR_SSL_WANT_READ || w == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (w <= 0) {
                snprintf(err, err_sz, "HTTPS write failed");
                goto cleanup;
            }
            sent += w;
        }

        // Read response headers
        char hdr[8192];
        size_t hdr_len = 0;
        char *body_start = NULL;
        while (hdr_len + 1 < sizeof(hdr)) {
            int r = mbedtls_ssl_read(&ssl, (unsigned char *)hdr + hdr_len, sizeof(hdr) - 1 - hdr_len);
            if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (r <= 0) break;
            hdr_len += (size_t)r;
            hdr[hdr_len] = '\0';
            body_start = strstr(hdr, "\r\n\r\n");
            if (body_start) break;
        }
        if (!body_start) {
            snprintf(err, err_sz, "Invalid HTTP response");
            goto cleanup;
        }
        *body_start = '\0';
        const unsigned char *initial_body = (const unsigned char *)(body_start + 4);
        size_t initial_body_len = hdr_len - (size_t)(initial_body - (const unsigned char *)hdr);

        if (sscanf(hdr, "HTTP/%*d.%*d %d", &status_code) != 1) {
            snprintf(err, err_sz, "Bad HTTP status line");
            goto cleanup;
        }

        long long content_length = -1;
        int chunked = 0;
        for (char *line = strstr(hdr, "\r\n"); line; line = strstr(line, "\r\n")) {
            line += 2;
            if (!strncasecmp(line, "Location:", 9)) {
                const char *v = line + 9;
                while (*v == ' ' || *v == '\t') ++v;
                const char *end = strstr(v, "\r\n");
                size_t len = end ? (size_t)(end - v) : strlen(v);
                if (len < sizeof(redirect)) {
                    memcpy(redirect, v, len);
                    redirect[len] = '\0';
                }
            } else if (!strncasecmp(line, "Content-Length:", 15)) {
                content_length = atoll(line + 15);
            } else if (!strncasecmp(line, "Transfer-Encoding:", 18) && has_substr_ci(line, "chunked")) {
                chunked = 1;
            }
        }

        if (status_code == 301 || status_code == 302 || status_code == 303 ||
            status_code == 307 || status_code == 308) {
            if (!redirect[0]) {
                snprintf(err, err_sz, "HTTP %d without Location", status_code);
                goto cleanup;
            }
            if (redirect[0] == '/') {
                snprintf(url, sizeof(url), "https://%s%s", host, redirect);
            } else {
                snprintf(url, sizeof(url), "%s", redirect);
            }
            rc = 2; // follow redirect
            goto cleanup;
        }

        if (status_code != 200) {
            snprintf(err, err_sz, "GitHub returned HTTP %d", status_code);
            goto cleanup;
        }

        size_t total = 0;
        size_t last_reported = 0;
        unsigned char *io = (unsigned char *)malloc(32768);
        if (!io) {
            snprintf(err, err_sz, "Out of memory");
            goto cleanup;
        }

        // Helper to consume body bytes (if chunked on small version.txt, strip simple chunk framing)
        if (out_file) {
            if (initial_body_len) {
                if (fwrite(initial_body, 1, initial_body_len, out_file) != initial_body_len) {
                    free(io);
                    snprintf(err, err_sz, "SD write failed");
                    goto cleanup;
                }
                total += initial_body_len;
            }
            while (!is_cancelled()) {
                int r = mbedtls_ssl_read(&ssl, io, 32768);
                if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
                if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == 0) break;
                if (r < 0) {
                    free(io);
                    snprintf(err, err_sz, "Download interrupted (-0x%x)", (unsigned)-r);
                    goto cleanup;
                }
                if (fwrite(io, 1, (size_t)r, out_file) != (size_t)r) {
                    free(io);
                    snprintf(err, err_sz, "SD write failed");
                    goto cleanup;
                }
                total += (size_t)r;
                if (total - last_reported >= 262144) {
                    last_reported = total;
                    char msg[128];
                    if (content_length > 0) {
                        snprintf(msg, sizeof(msg), "Downloading %.1f / %.1f MB...",
                                 (double)total / 1048576.0, (double)content_length / 1048576.0);
                    } else {
                        snprintf(msg, sizeof(msg), "Downloading %.1f MB...", (double)total / 1048576.0);
                    }
                    set_status(UPD_WORKING, msg, "Do not close the app while downloading.");
                }
                if (content_length >= 0 && (long long)total >= content_length) break;
            }
        } else if (out_buf && buf_cap > 1) {
            size_t copy = initial_body_len < buf_cap - 1 ? initial_body_len : buf_cap - 1;
            memcpy(out_buf, initial_body, copy);
            total = copy;
            while (total < buf_cap - 1 && !is_cancelled()) {
                int r = mbedtls_ssl_read(&ssl, io, 4096);
                if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
                if (r <= 0) break;
                size_t room = (buf_cap - 1) - total;
                size_t take = (size_t)r < room ? (size_t)r : room;
                memcpy(out_buf + total, io, take);
                total += take;
                if (content_length >= 0 && (long long)total >= content_length) break;
            }
            out_buf[total] = '\0';
            if (chunked) {
                // First line is hex chunk length, second line is payload
                char *crlf = strstr(out_buf, "\r\n");
                if (crlf) {
                    char *start = crlf + 2;
                    char *end = strstr(start, "\r\n");
                    if (end) *end = '\0';
                    memmove(out_buf, start, strlen(start) + 1);
                }
            }
        }
        free(io);
        if (is_cancelled()) {
            snprintf(err, err_sz, "Cancelled");
            goto cleanup;
        }
        if (out_bytes) *out_bytes = total;
        rc = 0;

cleanup:
        mbedtls_ssl_close_notify(&ssl);
        if (sock_fd >= 0) close(sock_fd);
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&conf);
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&entropy);
        if (rc == 2) continue;
        return rc;
    }
    snprintf(err, err_sz, "Too many redirects");
    return -1;
}

static void trim_version(char *s)
{
    while (*s && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) memmove(s, s + 1, strlen(s));
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
}

static void *updater_worker(void *arg)
{
    const int is_official = (int)(intptr_t)arg;
    const char *chan = is_official ? "Official" : "Beta";
    char err[192] = "";

    set_status(UPD_WORKING, "Initializing network...", chan);
    const Result r_rng = csrngInitialize();
    if (R_FAILED(r_rng)) {
        snprintf(err, sizeof(err), "csrngInitialize failed (0x%x)", (unsigned)r_rng);
        set_status(UPD_FAILED, "Update failed", err);
        goto done;
    }
    const Result r_sock = socketInitializeDefault();
    if (R_FAILED(r_sock)) {
        csrngExit();
        snprintf(err, sizeof(err), "socketInitializeDefault failed (0x%x)", (unsigned)r_sock);
        set_status(UPD_FAILED, "Update failed", err);
        goto done;
    }

    char ver_url[256], nro_url[256];
    if (is_official) {
        snprintf(ver_url, sizeof(ver_url),
                 "https://github.com/%s/releases/latest/download/version.txt", UPDATER_REPO);
        snprintf(nro_url, sizeof(nro_url),
                 "https://github.com/%s/releases/latest/download/sons-of-sparta-nx2.nro", UPDATER_REPO);
    } else {
        snprintf(ver_url, sizeof(ver_url),
                 "https://github.com/%s/releases/download/beta/version.txt", UPDATER_REPO);
        snprintf(nro_url, sizeof(nro_url),
                 "https://github.com/%s/releases/download/beta/sons-of-sparta-nx2.nro", UPDATER_REPO);
    }

    set_status(UPD_WORKING, "Checking GitHub release...", chan);
    char remote_ver[128] = "";
    if (https_get(ver_url, NULL, remote_ver, sizeof(remote_ver), NULL, err, sizeof(err)) != 0) {
        say("Updater (%s): version check failed: %s\n", chan, err);
        set_status(UPD_FAILED, "Could not check update", err);
        goto net_done;
    }
    trim_version(remote_ver);
    say("Updater (%s): local='%s' remote='%s'\n", chan, g_current_ver, remote_ver);
    if (remote_ver[0] && g_current_ver[0] && !strcmp(remote_ver, g_current_ver)) {
        char detail[192];
        snprintf(detail, sizeof(detail), "Channel: %s | Version: %s", chan, remote_ver);
        set_status(UPD_UP_TO_DATE, "Already up to date!", detail);
        goto net_done;
    }

    char dl_detail[192];
    snprintf(dl_detail, sizeof(dl_detail), "Updating %s -> %s (%s)",
             g_current_ver[0] ? g_current_ver : "dev", remote_ver[0] ? remote_ver : "latest", chan);
    set_status(UPD_WORKING, "Downloading NRO...", dl_detail);

    remove(UPDATER_TMP_PATH);
    FILE *f = fopen(UPDATER_TMP_PATH, "wb");
    if (!f) {
        set_status(UPD_FAILED, "Cannot write temporary NRO", UPDATER_TMP_PATH);
        goto net_done;
    }
    size_t downloaded = 0;
    const int dl_rc = https_get(nro_url, f, NULL, 0, &downloaded, err, sizeof(err));
    fflush(f);
    (void)fsync(fileno(f));
    fclose(f);
    if (dl_rc != 0) {
        remove(UPDATER_TMP_PATH);
        say("Updater (%s): download failed: %s\n", chan, err);
        set_status(UPD_FAILED, "Download failed", err);
        goto net_done;
    }

    // Validate NRO0 header and minimum size before replacing installed binary.
    unsigned char hdr[0x20] = {0};
    FILE *vf = fopen(UPDATER_TMP_PATH, "rb");
    const size_t nread = vf ? fread(hdr, 1, sizeof(hdr), vf) : 0;
    if (vf) fclose(vf);
    if (downloaded < (1u << 20) || nread < sizeof(hdr) || memcmp(hdr + 0x10, "NRO0", 4) != 0) {
        remove(UPDATER_TMP_PATH);
        say("Updater: downloaded file is not a valid NRO (%zu bytes)\n", downloaded);
        set_status(UPD_FAILED, "Invalid NRO file", "Download was corrupted; existing NRO kept.");
        goto net_done;
    }

    set_status(UPD_WORKING, "Installing update...", "Replacing sons-of-sparta-nx2.nro");
    // Horizon keeps an open handle to the running NRO while romfs is mounted; unmount first.
    romfsExit();
    remove(UPDATER_NRO_PATH);
    if (rename(UPDATER_TMP_PATH, UPDATER_NRO_PATH) != 0) {
        romfsInit();
        say("Updater: rename failed (errno=%d)\n", errno);
        set_status(UPD_FAILED, "Install failed", "Could not replace NRO on SD card.");
        goto net_done;
    }

    say("Updater (%s): installed %s (%zu bytes)\n", chan, remote_ver, downloaded);
    snprintf(dl_detail, sizeof(dl_detail), "Installed %s (%s). Press A to relaunch.",
             remote_ver[0] ? remote_ver : "update", chan);
    set_status(UPD_INSTALLED, "Update installed!", dl_detail);

net_done:
    socketExit();
    csrngExit();
done:
    pthread_mutex_lock(&g_lock);
    g_worker_done = 1;
    ++g_serial;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

static int notice_relaunch(void *context, BbLauncher *menu)
{
    (void)context;
    (void)menu;
    g_relaunch = 1;
    return BB_LAUNCHER_RESULT_QUIT;
}

static int notice_cancel(void *context, BbLauncher *menu)
{
    (void)context;
    pthread_mutex_lock(&g_lock);
    g_cancel = 1;
    pthread_mutex_unlock(&g_lock);
    g_notice_open = 0;
    bb_launcher_notice(menu, NULL);
    return BB_LAUNCHER_RESULT_NONE;
}

static int activate_update(void *context, BbLauncher *menu)
{
    (void)context;
    if (g_thread_live) return BB_LAUNCHER_RESULT_NONE;

    const int channel_idx = bb_launcher_value(menu, "update_channel");
    const int is_official = (channel_idx == 1);

    pthread_mutex_lock(&g_lock);
    g_cancel = 0;
    g_worker_done = 0;
    g_phase = UPD_WORKING;
    snprintf(g_status_text, sizeof(g_status_text), "Starting update...");
    snprintf(g_status_detail, sizeof(g_status_detail), "Channel: %s", is_official ? "Official" : "Beta");
    ++g_serial;
    pthread_mutex_unlock(&g_lock);

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    if (pthread_create(&g_thread, &attr, updater_worker, (void *)(intptr_t)is_official) == 0) {
        g_thread_live = 1;
    } else {
        set_status(UPD_FAILED, "Could not start updater thread", "");
    }
    pthread_attr_destroy(&attr);
    g_notice_open = 1;
    g_seen = 0;
    bb_launcher_updater_tick(menu);
    return BB_LAUNCHER_RESULT_NONE;
}

void bb_launcher_updater_add(BbLauncher *menu, const char *config_path, const char *current_version,
                             void (*report)(const char *format, ...))
{
    g_menu = menu;
    g_report = report;
    g_relaunch = 0;
    g_notice_open = 0;
    snprintf(g_config_path, sizeof(g_config_path), "%s", config_path ? config_path : "");
    snprintf(g_current_ver, sizeof(g_current_ver), "%s", current_version ? current_version : "");
    snprintf(g_cur_shown, sizeof(g_cur_shown), "%s", g_current_ver[0] ? g_current_ver : "dev");

    const int page = bb_launcher_add_page(menu, "Update");
    if (page < 0) return;

    char saved_ch[32] = "beta";
    if (config_path) bb_config_get(config_path, "update_channel", saved_ch, sizeof(saved_ch));
    const int ch_index = (!strcasecmp(saved_ch, "official")) ? 1 : 0;

    const BbLauncherRow ch_row = {
        .key = "update_channel",
        .label = "Channel",
        .help = "Beta gets every dev build from main; Official tracks tagged releases.",
        .count = 2,
        .values = {"beta", "official"},
        .shown = {"Beta", "Official"},
        .index = ch_index,
        .fallback = 0,
    };
    bb_launcher_add_row(menu, page, &ch_row);

    const BbLauncherRow ver_row = {
        .key = "current_version",
        .label = "Installed version",
        .help = "Version currently running on this Switch 2.",
        .count = 1,
        .values = {g_cur_shown},
        .shown = {g_cur_shown},
        .index = 0,
        .read_only = 1,
    };
    bb_launcher_add_row(menu, page, &ver_row);

    const BbLauncherRow go_row = {
        .key = "check_update",
        .label = "Check & Update",
        .help = "Downloads the latest NRO from GitHub Releases and relaunches.",
        .count = 1,
        .values = {""},
        .shown = {"Press A"},
        .index = 0,
        .activate = activate_update,
    };
    bb_launcher_add_row(menu, page, &go_row);
}

void bb_launcher_updater_tick(BbLauncher *menu)
{
    if (!menu) return;
    int done = 0, phase = 0;
    unsigned serial = 0;
    pthread_mutex_lock(&g_lock);
    done = g_worker_done;
    phase = g_phase;
    serial = g_serial;
    if (serial != g_seen) {
        snprintf(g_notice_text, sizeof(g_notice_text), "%s", g_status_text);
        snprintf(g_notice_detail, sizeof(g_notice_detail), "%s", g_status_detail);
    }
    pthread_mutex_unlock(&g_lock);

    if (done && g_thread_live) {
        pthread_join(g_thread, NULL);
        g_thread_live = 0;
    }

    if (g_notice_open && serial != g_seen) {
        g_seen = serial;
        BbLauncherNotice n = {
            .heading = "GitHub Updater",
            .text = g_notice_text,
            .detail = g_notice_detail,
            .back = (phase == UPD_WORKING) ? "Cancel" : "Back",
            .on_back = notice_cancel,
        };
        if (phase == UPD_INSTALLED) {
            n.accept = "Relaunch";
            n.on_accept = notice_relaunch;
        }
        bb_launcher_notice(menu, &n);
        bb_launcher_redraw(menu);
    }
}

void bb_launcher_updater_end(void)
{
    if (g_thread_live) {
        pthread_mutex_lock(&g_lock);
        g_cancel = 1;
        pthread_mutex_unlock(&g_lock);
        pthread_join(g_thread, NULL);
        g_thread_live = 0;
    }
    if (g_relaunch) {
        const char *args = "\"" UPDATER_NRO_PATH "\" launcher";
        envSetNextLoad(UPDATER_NRO_PATH, args);
    }
}

int bb_launcher_updater_relaunch_requested(void)
{
    return g_relaunch;
}
