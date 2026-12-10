/*
 * hy320f-hdmi-view: lightweight native Wayland fullscreen viewer for
 * hy320f-hdmi (replaces mpv --vo=wlshm in `hy320f-hdmi show`).
 *
 * Links only libwayland-client + libc for ~20 ms cold startup off SD card.
 * Holds a still fullscreen black wl_shm surface so the compositor hides the
 * launcher while hy320f-hdmid fades the desktop OSD layer over the hardware
 * HDMI video overlay. Only commits a new frame when the status text changes,
 * avoiding DRM page flips that would re-enable the desktop layer.
 *
 * Build (cross-compile for aarch64):
 *   wayland-scanner client-header xdg-shell.xml xdg-shell-client-protocol.h
 *   wayland-scanner private-code  xdg-shell.xml xdg-shell-client-protocol.c
 *   wayland-scanner client-header viewporter.xml viewporter-client-protocol.h
 *   wayland-scanner private-code  viewporter.xml viewporter-client-protocol.c
 *   aarch64-linux-gnu-gcc -O2 -Wall -Wextra -o hdmi-view \
 *       hdmi-view.c xdg-shell-client-protocol.c viewporter-client-protocol.c \
 *       -lwayland-client
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "viewporter-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define RUN_DIR     "/run/hy320f-hdmi"
#define PID_FILE    RUN_DIR "/pid"
#define STATUS_FILE RUN_DIR "/status"
#define SHOW_FILE   RUN_DIR "/show"
#define APP_ID      "hy320f-hdmi"
#define WIN_TITLE   "HDMI"
#define POLL_MS     500
#define LOST_POLLS  10 /* 5 s at 500 ms per poll */

/* Render buffer dimensions when wp_viewporter is available (scaled 3x to 1080p). */
#define BUF_W_SCALED 640
#define BUF_H_SCALED 360

static volatile sig_atomic_t g_quit = 0;

static void on_signal(int sig) {
    (void)sig;
    g_quit = 1;
}

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

/* ---------- Minimal crisp 8x12 bitmap font (ASCII + German/× glyphs) ---------- */
struct glyph {
    uint32_t cp;
    uint8_t rows[12];
};

static const struct glyph FONT[] = {
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    {'-', {0x00,0x00,0x00,0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00,0x00}},
    {':', {0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00,0x00,0x00}},
    {'0', {0x00,0x3C,0x66,0x6E,0x76,0x66,0x66,0x66,0x3C,0x00,0x00,0x00}},
    {'1', {0x00,0x18,0x38,0x18,0x18,0x18,0x18,0x18,0x7E,0x00,0x00,0x00}},
    {'2', {0x00,0x3C,0x66,0x06,0x0C,0x18,0x30,0x60,0x7E,0x00,0x00,0x00}},
    {'3', {0x00,0x3C,0x66,0x06,0x1C,0x06,0x06,0x66,0x3C,0x00,0x00,0x00}},
    {'4', {0x00,0x0C,0x1C,0x3C,0x6C,0x6C,0x7E,0x0C,0x0C,0x00,0x00,0x00}},
    {'5', {0x00,0x7E,0x60,0x7C,0x06,0x06,0x06,0x66,0x3C,0x00,0x00,0x00}},
    {'6', {0x00,0x3C,0x60,0x60,0x7C,0x66,0x66,0x66,0x3C,0x00,0x00,0x00}},
    {'7', {0x00,0x7E,0x06,0x0C,0x18,0x18,0x18,0x18,0x18,0x00,0x00,0x00}},
    {'8', {0x00,0x3C,0x66,0x66,0x3C,0x66,0x66,0x66,0x3C,0x00,0x00,0x00}},
    {'9', {0x00,0x3C,0x66,0x66,0x3E,0x06,0x06,0x66,0x3C,0x00,0x00,0x00}},
    {'A', {0x00,0x18,0x3C,0x66,0x66,0x7E,0x66,0x66,0x66,0x00,0x00,0x00}},
    {'B', {0x00,0x7C,0x66,0x66,0x7C,0x66,0x66,0x66,0x7C,0x00,0x00,0x00}},
    {'C', {0x00,0x3C,0x66,0x60,0x60,0x60,0x60,0x66,0x3C,0x00,0x00,0x00}},
    {'D', {0x00,0x78,0x6C,0x66,0x66,0x66,0x66,0x6C,0x78,0x00,0x00,0x00}},
    {'E', {0x00,0x7E,0x60,0x60,0x78,0x60,0x60,0x60,0x7E,0x00,0x00,0x00}},
    {'F', {0x00,0x7E,0x60,0x60,0x78,0x60,0x60,0x60,0x60,0x00,0x00,0x00}},
    {'G', {0x00,0x3C,0x66,0x60,0x60,0x6E,0x66,0x66,0x3E,0x00,0x00,0x00}},
    {'H', {0x00,0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x66,0x00,0x00,0x00}},
    {'I', {0x00,0x3C,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00}},
    {'J', {0x00,0x1E,0x0C,0x0C,0x0C,0x0C,0x6C,0x6C,0x38,0x00,0x00,0x00}},
    {'K', {0x00,0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0x66,0x00,0x00,0x00}},
    {'L', {0x00,0x60,0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00,0x00,0x00}},
    {'M', {0x00,0x63,0x77,0x7F,0x6B,0x63,0x63,0x63,0x63,0x00,0x00,0x00}},
    {'N', {0x00,0x66,0x76,0x7E,0x7E,0x6E,0x66,0x66,0x66,0x00,0x00,0x00}},
    {'O', {0x00,0x3C,0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00}},
    {'P', {0x00,0x7C,0x66,0x66,0x7C,0x60,0x60,0x60,0x60,0x00,0x00,0x00}},
    {'Q', {0x00,0x3C,0x66,0x66,0x66,0x66,0x6A,0x6C,0x36,0x00,0x00,0x00}},
    {'R', {0x00,0x7C,0x66,0x66,0x7C,0x6C,0x66,0x66,0x66,0x00,0x00,0x00}},
    {'S', {0x00,0x3C,0x66,0x60,0x3C,0x06,0x06,0x66,0x3C,0x00,0x00,0x00}},
    {'T', {0x00,0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00,0x00,0x00}},
    {'U', {0x00,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00}},
    {'V', {0x00,0x66,0x66,0x66,0x66,0x66,0x3C,0x3C,0x18,0x00,0x00,0x00}},
    {'W', {0x00,0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x63,0x00,0x00,0x00}},
    {'X', {0x00,0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x66,0x00,0x00,0x00}},
    {'Y', {0x00,0x66,0x66,0x3C,0x18,0x18,0x18,0x18,0x18,0x00,0x00,0x00}},
    {'Z', {0x00,0x7E,0x06,0x0C,0x18,0x30,0x60,0x60,0x7E,0x00,0x00,0x00}},
    {'a', {0x00,0x00,0x00,0x3C,0x06,0x3E,0x66,0x66,0x3E,0x00,0x00,0x00}},
    {'b', {0x00,0x60,0x60,0x7C,0x66,0x66,0x66,0x66,0x7C,0x00,0x00,0x00}},
    {'c', {0x00,0x00,0x00,0x3C,0x66,0x60,0x60,0x66,0x3C,0x00,0x00,0x00}},
    {'d', {0x00,0x06,0x06,0x3E,0x66,0x66,0x66,0x66,0x3E,0x00,0x00,0x00}},
    {'e', {0x00,0x00,0x00,0x3C,0x66,0x7E,0x60,0x66,0x3C,0x00,0x00,0x00}},
    {'f', {0x00,0x1C,0x30,0x30,0x7C,0x30,0x30,0x30,0x30,0x00,0x00,0x00}},
    {'g', {0x00,0x00,0x00,0x3E,0x66,0x66,0x66,0x3E,0x06,0x66,0x3C,0x00}},
    {'h', {0x00,0x60,0x60,0x7C,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00}},
    {'i', {0x00,0x18,0x00,0x38,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00}},
    {'j', {0x00,0x0C,0x00,0x1C,0x0C,0x0C,0x0C,0x0C,0x0C,0x6C,0x38,0x00}},
    {'k', {0x00,0x60,0x60,0x66,0x6C,0x78,0x6C,0x66,0x66,0x00,0x00,0x00}},
    {'l', {0x00,0x38,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00}},
    {'m', {0x00,0x00,0x00,0x66,0x7F,0x6B,0x6B,0x63,0x63,0x00,0x00,0x00}},
    {'n', {0x00,0x00,0x00,0x7C,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00}},
    {'o', {0x00,0x00,0x00,0x3C,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00}},
    {'p', {0x00,0x00,0x00,0x7C,0x66,0x66,0x66,0x7C,0x60,0x60,0x60,0x00}},
    {'q', {0x00,0x00,0x00,0x3E,0x66,0x66,0x66,0x3E,0x06,0x06,0x06,0x00}},
    {'r', {0x00,0x00,0x00,0x6C,0x76,0x60,0x60,0x60,0x60,0x00,0x00,0x00}},
    {'s', {0x00,0x00,0x00,0x3E,0x60,0x3C,0x06,0x66,0x3C,0x00,0x00,0x00}},
    {'t', {0x00,0x30,0x30,0x7C,0x30,0x30,0x30,0x36,0x1C,0x00,0x00,0x00}},
    {'u', {0x00,0x00,0x00,0x66,0x66,0x66,0x66,0x66,0x3E,0x00,0x00,0x00}},
    {'v', {0x00,0x00,0x00,0x66,0x66,0x66,0x3C,0x3C,0x18,0x00,0x00,0x00}},
    {'w', {0x00,0x00,0x00,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00,0x00,0x00}},
    {'x', {0x00,0x00,0x00,0x66,0x3C,0x18,0x3C,0x66,0x66,0x00,0x00,0x00}},
    {'y', {0x00,0x00,0x00,0x66,0x66,0x66,0x66,0x3E,0x06,0x66,0x3C,0x00}},
    {'z', {0x00,0x00,0x00,0x7E,0x0C,0x18,0x30,0x60,0x7E,0x00,0x00,0x00}},
    {0x00D7, {0x00,0x00,0x00,0x66,0x3C,0x18,0x3C,0x66,0x00,0x00,0x00,0x00}}, /* × */
    {0x00E4, {0x00,0x24,0x00,0x3C,0x06,0x3E,0x66,0x66,0x3E,0x00,0x00,0x00}}, /* ä */
    {0x00F6, {0x00,0x24,0x00,0x3C,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00}}, /* ö */
    {0x00FC, {0x00,0x24,0x00,0x66,0x66,0x66,0x66,0x66,0x3E,0x00,0x00,0x00}}, /* ü */
};

static const uint8_t *find_glyph(uint32_t cp) {
    for (size_t i = 0; i < sizeof(FONT) / sizeof(FONT[0]); i++) {
        if (FONT[i].cp == cp)
            return FONT[i].rows;
    }
    return FONT[0].rows;
}

static uint32_t next_utf8(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    uint32_t cp = *s;
    if (cp == 0)
        return 0;
    if (cp < 0x80) {
        *p += 1;
        return cp;
    }
    if ((cp & 0xE0) == 0xC0 && s[1]) {
        cp = ((cp & 0x1F) << 6) | (s[1] & 0x3F);
        *p += 2;
        return cp;
    }
    *p += 1;
    return '?';
}

/* ---------- Status / locale helpers ---------- */
static bool is_german(void) {
    const char *lang = getenv("LC_ALL");
    if (!lang || !*lang) lang = getenv("LC_MESSAGES");
    if (!lang || !*lang) lang = getenv("LANG");
    return lang && strncmp(lang, "de", 2) == 0;
}

static void read_status(char *buf, size_t cap) {
    char pidbuf[32];
    FILE *f = fopen(PID_FILE, "r");
    if (!f) {
        snprintf(buf, cap, "absent");
        return;
    }
    long pid = 0;
    bool ok = fgets(pidbuf, sizeof(pidbuf), f) && (pid = strtol(pidbuf, NULL, 10)) > 0;
    fclose(f);
    if (!ok) {
        snprintf(buf, cap, "absent");
        return;
    }
    char procpath[64];
    snprintf(procpath, sizeof(procpath), "/proc/%ld", pid);
    struct stat st;
    if (stat(procpath, &st) != 0) {
        snprintf(buf, cap, "absent");
        return;
    }
    f = fopen(STATUS_FILE, "r");
    if (!f) {
        snprintf(buf, cap, "absent");
        return;
    }
    if (!fgets(buf, (int)cap, f)) {
        snprintf(buf, cap, "absent");
    } else {
        size_t n = strlen(buf);
        while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
            buf[--n] = '\0';
    }
    fclose(f);
}

static const char *page_text(const char *status, bool de) {
    if (strncmp(status, "signal", 6) == 0)
        return "";
    if (strcmp(status, "absent") == 0)
        return de ? "HDMI-Eingang: nicht verfügbar" : "HDMI input: not available";
    if (strncmp(status, "unsupported", 11) == 0)
        return de ? "HDMI: nur 1920×1080 wird angezeigt" : "HDMI: only 1920×1080 is shown";
    return de ? "HDMI: kein Signal" : "HDMI: no signal";
}

static void write_show_pid(void) {
    FILE *f = fopen(SHOW_FILE, "w");
    if (!f)
        return;
    fprintf(f, "%d\n", (int)getpid());
    fclose(f);
}

static void remove_show_pid_if_ours(void) {
    FILE *f = fopen(SHOW_FILE, "r");
    if (!f)
        return;
    long pid = 0;
    int got = fscanf(f, "%ld", &pid);
    fclose(f);
    if (got == 1 && pid == (long)getpid())
        unlink(SHOW_FILE);
}

/* ---------- SHM double buffer ---------- */
struct shm_buf {
    struct wl_buffer *wl;
    uint32_t *pixels;
    size_t size;
    int w, h;
    bool busy;
};

static void buf_release(void *data, struct wl_buffer *wl) {
    (void)wl;
    struct shm_buf *b = data;
    b->busy = false;
}

static const struct wl_buffer_listener buf_listener = {
    .release = buf_release,
};

static bool shm_buf_create(struct wl_shm *shm, struct shm_buf *b, int w, int h) {
    memset(b, 0, sizeof(*b));
    size_t stride = (size_t)w * 4;
    size_t size = stride * (size_t)h;
    int fd = memfd_create("hy320f-hdmi-view", MFD_CLOEXEC);
    if (fd < 0)
        return false;
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return false;
    }
    void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        return false;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
    close(fd);
    if (!pool) {
        munmap(mem, size);
        return false;
    }
    b->wl = wl_shm_pool_create_buffer(pool, 0, w, h, (int32_t)stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    if (!b->wl) {
        munmap(mem, size);
        return false;
    }
    wl_buffer_add_listener(b->wl, &buf_listener, b);
    b->pixels = mem;
    b->size = size;
    b->w = w;
    b->h = h;
    return true;
}

static void shm_buf_destroy(struct shm_buf *b) {
    if (b->wl)
        wl_buffer_destroy(b->wl);
    if (b->pixels)
        munmap(b->pixels, b->size);
    memset(b, 0, sizeof(*b));
}

static void render_text(struct shm_buf *b, const char *text, int scale) {
    memset(b->pixels, 0, b->size);
    if (!text || !*text)
        return;

    uint32_t cps[128];
    size_t n = 0;
    const char *p = text;
    while (*p && n < 127) {
        uint32_t cp = next_utf8(&p);
        if (!cp) break;
        cps[n++] = cp;
    }
    if (n == 0)
        return;

    int adv = 9 * scale;
    int total_w = (int)n * adv - scale;
    int total_h = 12 * scale;
    int x0 = (b->w - total_w) / 2;
    int y0 = (b->h - total_h) / 2;
    const uint32_t fg = 0xFFE6E6E6u;

    for (size_t i = 0; i < n; i++) {
        const uint8_t *rows = find_glyph(cps[i]);
        int gx = x0 + (int)i * adv;
        for (int r = 0; r < 12; r++) {
            uint8_t bits = rows[r];
            if (!bits) continue;
            for (int c = 0; c < 8; c++) {
                if (!(bits & (0x80u >> c))) continue;
                for (int sy = 0; sy < scale; sy++) {
                    int py = y0 + r * scale + sy;
                    if (py < 0 || py >= b->h) continue;
                    uint32_t *row = b->pixels + (size_t)py * (size_t)b->w;
                    for (int sx = 0; sx < scale; sx++) {
                        int px = gx + c * scale + sx;
                        if (px >= 0 && px < b->w)
                            row[px] = fg;
                    }
                }
            }
        }
    }
}

/* ---------- Wayland state ---------- */
struct app {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wp_viewporter *viewporter;
    struct xdg_wm_base *wm_base;
    struct wl_seat *seat;
    struct wl_keyboard *keyboard;
    struct wl_pointer *pointer;

    struct wl_surface *surface;
    struct wp_viewport *viewport;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;

    int dst_w, dst_h;
    int committed_w, committed_h;
    int buf_w, buf_h;
    int font_scale;
    bool configured;
    bool buffers_ready;
    struct shm_buf bufs[2];
    const char *shown_text;
    bool de;
};

static void commit_text(struct app *app, const char *text) {
    if (!app->buffers_ready) {
        if (app->viewporter) {
            app->buf_w = BUF_W_SCALED;
            app->buf_h = BUF_H_SCALED;
            app->font_scale = 2;
        } else {
            app->buf_w = app->dst_w > 0 ? app->dst_w : 1920;
            app->buf_h = app->dst_h > 0 ? app->dst_h : 1080;
            app->font_scale = app->buf_w >= 1200 ? 4 : 2;
        }
        if (!shm_buf_create(app->shm, &app->bufs[0], app->buf_w, app->buf_h) ||
            !shm_buf_create(app->shm, &app->bufs[1], app->buf_w, app->buf_h)) {
            g_quit = 1;
            return;
        }
        if (app->viewporter && !app->viewport) {
            app->viewport = wp_viewporter_get_viewport(app->viewporter, app->surface);
        }
        app->buffers_ready = true;
    }

    struct shm_buf *b = !app->bufs[0].busy ? &app->bufs[0] : &app->bufs[1];
    render_text(b, text, app->font_scale);
    int dw = app->dst_w > 0 ? app->dst_w : 1920;
    int dh = app->dst_h > 0 ? app->dst_h : 1080;
    if (app->viewport) {
        wp_viewport_set_destination(app->viewport, dw, dh);
    }
    struct wl_region *opaque = wl_compositor_create_region(app->compositor);
    if (opaque) {
        wl_region_add(opaque, 0, 0, dw, dh);
        wl_surface_set_opaque_region(app->surface, opaque);
        wl_region_destroy(opaque);
    }
    b->busy = true;
    wl_surface_attach(app->surface, b->wl, 0, 0);
    wl_surface_damage_buffer(app->surface, 0, 0, b->w, b->h);
    wl_surface_commit(app->surface);
    app->committed_w = dw;
    app->committed_h = dh;
    app->shown_text = text;
}

static void wm_base_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
    .ping = wm_base_ping,
};

static void toplevel_configure(void *data, struct xdg_toplevel *tl,
                               int32_t w, int32_t h, struct wl_array *states) {
    (void)tl; (void)states;
    struct app *app = data;
    if (w > 0 && h > 0) {
        app->dst_w = w;
        app->dst_h = h;
    }
}

static void toplevel_close(void *data, struct xdg_toplevel *tl) {
    (void)data; (void)tl;
    g_quit = 1;
}

static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure,
    .close = toplevel_close,
};

static void xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    struct app *app = data;
    xdg_surface_ack_configure(xs, serial);
    if (!app->configured) {
        app->configured = true;
        commit_text(app, app->shown_text);
    } else if (app->viewport && app->dst_w > 0 && app->dst_h > 0 &&
               (app->dst_w != app->committed_w || app->dst_h != app->committed_h)) {
        wp_viewport_set_destination(app->viewport, app->dst_w, app->dst_h);
        struct wl_region *opaque = wl_compositor_create_region(app->compositor);
        if (opaque) {
            wl_region_add(opaque, 0, 0, app->dst_w, app->dst_h);
            wl_surface_set_opaque_region(app->surface, opaque);
            wl_region_destroy(opaque);
        }
        wl_surface_commit(app->surface);
        app->committed_w = app->dst_w;
        app->committed_h = app->dst_h;
    }
}

static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = xdg_surface_configure,
};

/* Keyboard */
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t sz) {
    (void)d; (void)k; (void)fmt; (void)sz;
    close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {
    (void)d; (void)k; (void)s; (void)sf; (void)keys;
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {
    (void)d; (void)k; (void)s; (void)sf;
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t t, uint32_t key, uint32_t state) {
    (void)d; (void)k; (void)serial; (void)t;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return;
    switch (key) {
    case KEY_ESC:
    case KEY_BACKSPACE:
    case KEY_Q:
    case KEY_BACK:
    case KEY_EXIT:
        g_quit = 1;
        break;
    default:
        break;
    }
}
static void kb_modifiers(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lck, uint32_t grp) {
    (void)d; (void)k; (void)s; (void)dep; (void)lat; (void)lck; (void)grp;
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {
    (void)d; (void)k; (void)rate; (void)delay;
}

static const struct wl_keyboard_listener kb_listener = {
    .keymap = kb_keymap,
    .enter = kb_enter,
    .leave = kb_leave,
    .key = kb_key,
    .modifiers = kb_modifiers,
    .repeat_info = kb_repeat,
};

/* Pointer */
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)sf; (void)x; (void)y;
    wl_pointer_set_cursor(p, serial, NULL, 0, 0);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
    (void)d; (void)p; (void)s; (void)sf;
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)t; (void)x; (void)y;
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t button, uint32_t state) {
    (void)d; (void)p; (void)s; (void)t;
    if (state != WL_POINTER_BUTTON_STATE_PRESSED)
        return;
    if (button == BTN_RIGHT || button == BTN_SIDE || button == BTN_BACK)
        g_quit = 1;
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
    (void)d; (void)p; (void)t; (void)a; (void)v;
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t dsc) { (void)d; (void)p; (void)a; (void)dsc; }

static const struct wl_pointer_listener ptr_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = ptr_axis,
    .frame = ptr_frame,
    .axis_source = ptr_axis_source,
    .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete,
};

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
    struct app *app = data;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !app->keyboard) {
        app->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(app->keyboard, &kb_listener, app);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && app->keyboard) {
        wl_keyboard_destroy(app->keyboard);
        app->keyboard = NULL;
    }
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
        app->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(app->pointer, &ptr_listener, app);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && app->pointer) {
        wl_pointer_destroy(app->pointer);
        app->pointer = NULL;
    }
}

static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_caps,
    .name = seat_name,
};

static void reg_global(void *data, struct wl_registry *reg, uint32_t id,
                       const char *iface, uint32_t ver) {
    struct app *app = data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        app->compositor = wl_registry_bind(reg, id, &wl_compositor_interface, ver < 4 ? ver : 4);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        app->shm = wl_registry_bind(reg, id, &wl_shm_interface, 1);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        app->wm_base = wl_registry_bind(reg, id, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(app->wm_base, &wm_base_listener, app);
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
        app->viewporter = wl_registry_bind(reg, id, &wp_viewporter_interface, 1);
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        app->seat = wl_registry_bind(reg, id, &wl_seat_interface, ver < 5 ? ver : 5);
        wl_seat_add_listener(app->seat, &seat_listener, app);
    }
}

static void reg_remove(void *d, struct wl_registry *r, uint32_t id) { (void)d; (void)r; (void)id; }

static const struct wl_registry_listener reg_listener = {
    .global = reg_global,
    .global_remove = reg_remove,
};

int main(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    struct app app;
    memset(&app, 0, sizeof(app));
    app.dst_w = 1920;
    app.dst_h = 1080;
    app.de = is_german();

    char status[128];
    read_status(status, sizeof(status));
    app.shown_text = page_text(status, app.de);

    app.display = wl_display_connect(NULL);
    if (!app.display) {
        fprintf(stderr, "hy320f-hdmi-view: cannot connect to Wayland display\n");
        return 1;
    }

    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &reg_listener, &app);
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.shm || !app.wm_base) {
        fprintf(stderr, "hy320f-hdmi-view: missing Wayland globals\n");
        wl_display_disconnect(app.display);
        return 1;
    }

    app.surface = wl_compositor_create_surface(app.compositor);
    app.xdg_surface = xdg_wm_base_get_xdg_surface(app.wm_base, app.surface);
    xdg_surface_add_listener(app.xdg_surface, &xdg_surface_listener, &app);
    app.toplevel = xdg_surface_get_toplevel(app.xdg_surface);
    xdg_toplevel_add_listener(app.toplevel, &toplevel_listener, &app);
    xdg_toplevel_set_app_id(app.toplevel, APP_ID);
    xdg_toplevel_set_title(app.toplevel, WIN_TITLE);
    xdg_toplevel_set_fullscreen(app.toplevel, NULL);
    wl_surface_commit(app.surface);

    /* Wait until the initial configure arrives and our first frame is committed. */
    while (!app.configured && !g_quit) {
        if (wl_display_dispatch(app.display) < 0)
            break;
    }
    if (!g_quit && app.configured) {
        wl_display_roundtrip(app.display);
        write_show_pid();
    }

    bool had_signal = strncmp(status, "signal", 6) == 0;
    int gone = 0;
    uint64_t last_check = monotonic_ms();
    int wl_fd = wl_display_get_fd(app.display);

    while (!g_quit) {
        while (wl_display_prepare_read(app.display) != 0) {
            if (wl_display_dispatch_pending(app.display) < 0) {
                g_quit = 1;
                break;
            }
        }
        if (g_quit) {
            wl_display_cancel_read(app.display);
            break;
        }
        if (wl_display_flush(app.display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(app.display);
            break;
        }

        uint64_t now = monotonic_ms();
        int timeout = (now - last_check >= POLL_MS) ? 0 : (int)(POLL_MS - (now - last_check));
        struct pollfd pfd = { .fd = wl_fd, .events = POLLIN };
        int r = poll(&pfd, 1, timeout);
        if (r > 0 && (pfd.revents & POLLIN)) {
            if (wl_display_read_events(app.display) < 0)
                break;
            if (wl_display_dispatch_pending(app.display) < 0)
                break;
        } else {
            wl_display_cancel_read(app.display);
            if (r < 0 && errno != EINTR)
                break;
        }

        now = monotonic_ms();
        if (now - last_check >= POLL_MS) {
            /* If we were frozen with SIGSTOP and resumed, reset the signal-loss grace timer. */
            if (now - last_check > 2000) {
                gone = 0;
                struct stat st;
                if (stat(SHOW_FILE, &st) != 0)
                    write_show_pid();
            }
            last_check = now;
            read_status(status, sizeof(status));
            const char *txt = page_text(status, app.de);
            if (strcmp(txt, app.shown_text) != 0) {
                commit_text(&app, txt);
            }
            if (strncmp(status, "signal", 6) == 0) {
                had_signal = true;
                gone = 0;
            } else if (had_signal) {
                gone++;
                if (gone >= LOST_POLLS)
                    g_quit = 1;
            }
        }
    }

    remove_show_pid_if_ours();

    shm_buf_destroy(&app.bufs[0]);
    shm_buf_destroy(&app.bufs[1]);
    if (app.viewport) wp_viewport_destroy(app.viewport);
    if (app.toplevel) xdg_toplevel_destroy(app.toplevel);
    if (app.xdg_surface) xdg_surface_destroy(app.xdg_surface);
    if (app.surface) wl_surface_destroy(app.surface);
    if (app.pointer) wl_pointer_destroy(app.pointer);
    if (app.keyboard) wl_keyboard_destroy(app.keyboard);
    if (app.seat) wl_seat_destroy(app.seat);
    if (app.viewporter) wp_viewporter_destroy(app.viewporter);
    if (app.wm_base) xdg_wm_base_destroy(app.wm_base);
    if (app.shm) wl_shm_destroy(app.shm);
    if (app.compositor) wl_compositor_destroy(app.compositor);
    if (app.registry) wl_registry_destroy(app.registry);
    wl_display_disconnect(app.display);
    return 0;
}
