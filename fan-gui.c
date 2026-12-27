/*
 * Fan Control GUI (Native C / GTK4 Edition)
 * Lightweight thermal & dual-fan controller for Clevo, Acer, Tuxedo, and OEM laptops.
 * Works across GNOME, KDE Plasma, Cinnamon, XFCE, MATE, LXQt, Sway, and Hyprland
 * (both Wayland and X11) with zero Python and zero Libadwaita dependency.
 *
 * Security model: All raw EC port I/O (CAP_SYS_RAWIO) stays inside the small
 * `fan-control` CLI binary. The GUI invokes it via shell-free fork/execv.
 *
 * Build:
 *   gcc -O2 -Wall -Wextra -std=c11 fan-gui.c -o fan-gui $(pkg-config --cflags --libs gtk4) -lm
 *
 * License: GPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static bool is_nvidia_dgpu_suspended(void) {
    for (int i = 0; i < 4; i++) {
        char vp[64], vb[32] = {0}, sp[64], sb[32] = {0};
        snprintf(vp, sizeof(vp), "/sys/class/drm/card%d/device/vendor", i);
        int fd = open(vp, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t n = read(fd, vb, sizeof(vb) - 1);
        close(fd);
        if (n <= 0 || !strstr(vb, "0x10de")) continue;
        snprintf(sp, sizeof(sp), "/sys/class/drm/card%d/device/power/runtime_status", i);
        fd = open(sp, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        n = read(fd, sb, sizeof(sb) - 1);
        close(fd);
        if (n > 0 && strstr(sb, "suspended")) return true;
    }
    return false;
}

#include <gtk/gtk.h>
#include <gdk/gdkkeysyms.h>

#define APP_ID      "io.github.shrey457.ClevoFanControl"
#define APP_VERSION "2.0.0"
#define HISTORY_LEN 60
#define CURVE_PTS   6
#define FAN_PI      3.14159265358979323846
#define FAN_PI_2    1.57079632679489661923

typedef enum {
    MODE_AUTO = 0,
    MODE_MAX,
    MODE_QUIET,
    MODE_CUSTOM,
    MODE_CURVE
} FanMode;

typedef struct {
    int temp;
    int duty;
} CurvePoint;

typedef struct {
    int cpu;
    int gpu;
    int fan1_duty;
    int fan2_duty;
    int fan1_rpm;
    int fan2_rpm;
    bool ec_ok;
} Telemetry;

typedef struct {
    char cli_path[512];
    bool has_cli;
    bool has_direct_io;
    bool locked_down;

    FanMode mode;
    bool linked_fans;
    bool block_ui_signals;
    int auto_duty;
    int ring[3];
    int ring_idx;
    int ring_fill;

    int cpu_hist[HISTORY_LEN];
    int gpu_hist[HISTORY_LEN];
    int hist_count;

    CurvePoint curve[CURVE_PTS];
    Telemetry tel;

    GtkWidget *window;
    GtkWidget *stack;
    GtkWidget *status_badge;
    GtkWidget *unlock_btn;
    GtkWidget *info_revealer;
    GtkWidget *info_label;

    GtkWidget *dial_cpu;
    GtkWidget *dial_gpu;
    GtkWidget *dial_f1;
    GtkWidget *dial_f2;
    GtkWidget *sub_cpu;
    GtkWidget *sub_gpu;
    GtkWidget *sub_f1;
    GtkWidget *sub_f2;

    GtkWidget *btn_mode[4];
    GtkWidget *custom_panel;
    GtkWidget *slider_f1;
    GtkWidget *slider_f2;
    GtkWidget *lbl_f1;
    GtkWidget *lbl_f2;
    GtkWidget *chk_link;

    GtkWidget *history_area;
    GtkWidget *curve_area;
    GtkWidget *spin_t[CURVE_PTS];
    GtkWidget *spin_d[CURVE_PTS];

    guint poll_id;
    guint write_id;
    int pending_f1;
    int pending_f2;
    bool pending_both;
} AppState;

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static bool read_small_file(const char *path, char *buf, size_t cap) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    return true;
}

static bool is_kernel_locked_down(void) {
    char buf[128] = {0};
    if (!read_small_file("/sys/kernel/security/lockdown", buf, sizeof(buf)))
        return false;
    return (strstr(buf, "[integrity]") != NULL || strstr(buf, "[confidentiality]") != NULL);
}

static void find_cli_binary(AppState *st) {
    static const char *const candidates[] = {
        "/usr/bin/fan-control",
        "/usr/local/bin/fan-control",
        "./fan-control",
        "./build/fan-control",
        NULL
    };
    st->cli_path[0] = '\0';
    st->has_cli = false;
    for (int i = 0; candidates[i]; i++) {
        if (access(candidates[i], X_OK) == 0) {
            snprintf(st->cli_path, sizeof(st->cli_path), "%s", candidates[i]);
            st->has_cli = true;
            return;
        }
    }
}

/* Shell-free fork/execv capturing stdout */
static int run_cmd_capture(char *const argv[], char *out, size_t out_cap) {
    if (!argv || !argv[0]) return -1;

    int pipefd[2] = { -1, -1 };
    if (out && out_cap > 0) {
        if (pipe2(pipefd, O_CLOEXEC) != 0)
            return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        if (pipefd[0] >= 0) close(pipefd[0]);
        if (pipefd[1] >= 0) close(pipefd[1]);
        return -1;
    }

    if (pid == 0) {
        if (pipefd[0] >= 0) close(pipefd[0]);
        if (pipefd[1] >= 0) {
            dup2(pipefd[1], STDOUT_FILENO);
            close(pipefd[1]);
        }
        int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (dn >= 0) {
            if (pipefd[1] < 0) dup2(dn, STDOUT_FILENO);
            dup2(dn, STDERR_FILENO);
            close(dn);
        }
        execv(argv[0], argv);
        _exit(127);
    }

    if (pipefd[1] >= 0) close(pipefd[1]);
    if (out && out_cap > 0) {
        size_t total = 0;
        while (total + 1 < out_cap) {
            ssize_t n = read(pipefd[0], out + total, out_cap - 1 - total);
            if (n <= 0) break;
            total += (size_t)n;
        }
        out[total] = '\0';
        close(pipefd[0]);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int run_fan_cli(const AppState *st, const char *arg1, const char *arg2, char *out, size_t cap) {
    if (!st->has_cli) return -1;
    char *argv[4];
    argv[0] = (char *)st->cli_path;
    argv[1] = (char *)arg1;
    argv[2] = (char *)arg2;
    argv[3] = NULL;
    return run_cmd_capture(argv, out, cap);
}

static bool parse_json_int(const char *json, const char *key, int *out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    char *end = NULL;
    errno = 0;
    long v = strtol(p, &end, 10);
    if (errno != 0 || end == p) return false;
    *out = (int)v;
    return true;
}

static int read_cpu_sysfs(void) {
    for (int z = 0; z < 8; z++) {
        char tp[64], dp[64], tb[64] = {0}, vb[32] = {0};
        snprintf(tp, sizeof(tp), "/sys/class/thermal/thermal_zone%d/type", z);
        if (!read_small_file(tp, tb, sizeof(tb))) continue;
        if (strstr(tb, "x86_pkg_temp") || strstr(tb, "TCPU") ||
            strstr(tb, "cpu") || strstr(tb, "acpitz")) {
            snprintf(dp, sizeof(dp), "/sys/class/thermal/thermal_zone%d/temp", z);
            if (read_small_file(dp, vb, sizeof(vb))) {
                int m = atoi(vb);
                int c = (m > 1000) ? (m / 1000) : m;
                if (c > 10 && c < 120) return c;
            }
        }
    }
    DIR *d = opendir("/sys/class/hwmon");
    if (!d) return 0;
    int best = 0;
    int rfd = dirfd(d);
    struct dirent *de;
    while (rfd >= 0 && (de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, "hwmon", 5) != 0) continue;
        int hfd = openat(rfd, de->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (hfd < 0) continue;
        int nfd = openat(hfd, "name", O_RDONLY | O_CLOEXEC);
        if (nfd >= 0) {
            char nb[64] = {0};
            ssize_t rn = read(nfd, nb, sizeof(nb) - 1);
            close(nfd);
            if (rn > 0 && (strstr(nb, "coretemp") || strstr(nb, "k10temp") || strstr(nb, "zenpower"))) {
                for (int i = 1; i <= 8; i++) {
                    char fn[32], vb[32] = {0};
                    snprintf(fn, sizeof(fn), "temp%d_input", i);
                    int tfd = openat(hfd, fn, O_RDONLY | O_CLOEXEC);
                    if (tfd >= 0) {
                        if (read(tfd, vb, sizeof(vb) - 1) > 0) {
                            int c = atoi(vb) / 1000;
                            if (c > best && c < 120) best = c;
                        }
                        close(tfd);
                    }
                }
            }
        }
        close(hfd);
    }
    closedir(d);
    return best;
}

static int read_gpu_sysfs(void) {
    DIR *d = opendir("/sys/class/hwmon");
    if (d) {
        int best = 0;
        int rfd = dirfd(d);
        struct dirent *de;
        while (rfd >= 0 && (de = readdir(d)) != NULL) {
            if (strncmp(de->d_name, "hwmon", 5) != 0) continue;
            int hfd = openat(rfd, de->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (hfd < 0) continue;
            int nfd = openat(hfd, "name", O_RDONLY | O_CLOEXEC);
            if (nfd >= 0) {
                char nb[64] = {0};
                ssize_t rn = read(nfd, nb, sizeof(nb) - 1);
                close(nfd);
                if (rn > 0 && (strstr(nb, "nvidia") || strstr(nb, "amdgpu") ||
                               strstr(nb, "i915") || strstr(nb, "xe"))) {
                    for (int i = 1; i <= 8; i++) {
                        char fn[32], vb[32] = {0};
                        snprintf(fn, sizeof(fn), "temp%d_input", i);
                        int tfd = openat(hfd, fn, O_RDONLY | O_CLOEXEC);
                        if (tfd >= 0) {
                            if (read(tfd, vb, sizeof(vb) - 1) > 0) {
                                int c = atoi(vb) / 1000;
                                if (c > best && c < 120) best = c;
                            }
                            close(tfd);
                        }
                    }
                }
            }
            close(hfd);
        }
        closedir(d);
        if (best > 0) return best;
    }

    /* Throttle nvidia-smi fallback (once every 10s) and skip if dGPU is suspended
       so we never wake a sleeping RTX/GTX card or spawn nvidia-smi every second. */
    static time_t s_last_nv_poll = 0;
    static int    s_last_nv_temp = 0;
    if (access("/usr/bin/nvidia-smi", X_OK) == 0 && !is_nvidia_dgpu_suspended()) {
        struct timespec ts;
        if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
            if (s_last_nv_poll == 0 || (ts.tv_sec - s_last_nv_poll) >= 10) {
                s_last_nv_poll = ts.tv_sec;
                char buf[32] = {0};
                char *argv[] = {
                    "/usr/bin/nvidia-smi",
                    "--query-gpu=temperature.gpu",
                    "--format=csv,noheader,nounits",
                    NULL
                };
                if (run_cmd_capture(argv, buf, sizeof(buf)) == 0) {
                    int t = atoi(buf);
                    if (t > 0 && t < 125) s_last_nv_temp = t;
                }
            }
        }
    }
    return s_last_nv_temp;
}

static Telemetry poll_telemetry(AppState *st) {
    Telemetry t = {0};
    if (st->has_cli) {
        char buf[512] = {0};
        if (run_fan_cli(st, "json", NULL, buf, sizeof(buf)) == 0) {
            int cpu = 0, gpu = 0, d1 = 0, d2 = 0, r1 = 0, r2 = 0;
            if (parse_json_int(buf, "cpu", &cpu)) {
                parse_json_int(buf, "gpu", &gpu);
                parse_json_int(buf, "fan1_duty", &d1);
                parse_json_int(buf, "fan2_duty", &d2);
                parse_json_int(buf, "fan1_rpm", &r1);
                parse_json_int(buf, "fan2_rpm", &r2);
                t.cpu = clamp_int(cpu, 0, 120);
                t.gpu = gpu > 0 ? clamp_int(gpu, 0, 120) : 0;
                t.fan1_duty = clamp_int(d1, 0, 100);
                t.fan2_duty = clamp_int(d2, 0, 100);
                t.fan1_rpm = r1 > 0 ? r1 : 0;
                t.fan2_rpm = r2 > 0 ? r2 : 0;
                t.ec_ok = true;
                st->has_direct_io = true;
                return t;
            }
        }
    }
    t.cpu = read_cpu_sysfs();
    t.gpu = read_gpu_sysfs();
    t.ec_ok = false;
    return t;
}

static void show_banner(AppState *st, const char *msg, bool is_error) {
    if (!st->info_revealer || !st->info_label) return;
    gtk_label_set_text(GTK_LABEL(st->info_label), msg);
    if (is_error) {
        gtk_widget_remove_css_class(st->info_label, "fan-info");
        gtk_widget_add_css_class(st->info_label, "fan-error");
    } else {
        gtk_widget_remove_css_class(st->info_label, "fan-error");
        gtk_widget_add_css_class(st->info_label, "fan-info");
    }
    gtk_revealer_set_reveal_child(GTK_REVEALER(st->info_revealer), TRUE);
}

static void hide_banner(AppState *st) {
    if (st->info_revealer)
        gtk_revealer_set_reveal_child(GTK_REVEALER(st->info_revealer), FALSE);
}

static bool write_fan_speed(AppState *st, int which, int pct) {
    if (!st->has_cli || st->locked_down) return false;
    pct = clamp_int(pct, 0, 100);
    char num[16];
    snprintf(num, sizeof(num), "%d", pct);
    const char *cmd = (which == 0) ? "set" : (which == 1 ? "set1" : "set2");
    return run_fan_cli(st, cmd, num, NULL, 0) == 0;
}

static bool write_fan_reset(AppState *st) {
    if (!st->has_cli || st->locked_down) return false;
    return run_fan_cli(st, "reset", NULL, NULL, 0) == 0;
}

/* Cross-DE dark/light detection via XDG Desktop Portal */
static void apply_portal_color_scheme(void) {
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return;

    GVariant *res = g_dbus_connection_call_sync(
        bus,
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.Settings",
        "Read",
        g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        200,
        NULL,
        NULL);

    if (res) {
        GVariant *outer = NULL;
        g_variant_get(res, "(v)", &outer);
        if (outer) {
            guint32 scheme = 0;
            if (g_variant_is_of_type(outer, G_VARIANT_TYPE_UINT32)) {
                g_variant_get(outer, "u", &scheme);
            } else if (g_variant_is_of_type(outer, G_VARIANT_TYPE_VARIANT)) {
                GVariant *inner = g_variant_get_variant(outer);
                if (inner && g_variant_is_of_type(inner, G_VARIANT_TYPE_UINT32))
                    g_variant_get(inner, "u", &scheme);
                if (inner) g_variant_unref(inner);
            }
            GtkSettings *settings = gtk_settings_get_default();
            if (settings) {
#if GTK_CHECK_VERSION(4, 20, 0)
                if (scheme == 1)
                    g_object_set(settings, "gtk-interface-color-scheme", GTK_INTERFACE_COLOR_SCHEME_DARK, NULL);
                else if (scheme == 2)
                    g_object_set(settings, "gtk-interface-color-scheme", GTK_INTERFACE_COLOR_SCHEME_LIGHT, NULL);
#else
                if (scheme == 1)
                    g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, NULL);
                else if (scheme == 2)
                    g_object_set(settings, "gtk-application-prefer-dark-theme", FALSE, NULL);
#endif
            }
            g_variant_unref(outer);
        }
        g_variant_unref(res);
    }
    g_object_unref(bus);
}

static bool is_dark_widget(GtkWidget *w) {
    GdkRGBA fg;
    gtk_widget_get_color(w, &fg);
    return (0.2126 * fg.red + 0.7152 * fg.green + 0.0722 * fg.blue) > 0.5;
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r > w * 0.5) r = w * 0.5;
    if (r > h * 0.5) r = h * 0.5;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -FAN_PI_2, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, FAN_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, FAN_PI_2, FAN_PI);
    cairo_arc(cr, x + r, y + r, r, FAN_PI, 1.5 * FAN_PI);
    cairo_close_path(cr);
}

static void draw_arc_dial(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                          int value, bool is_temp) {
    GdkRGBA fg;
    gtk_widget_get_color(GTK_WIDGET(area), &fg);

    double cx = width * 0.5;
    double cy = height * 0.5;
    double rad = (width < height ? width : height) * 0.5 - 8.0;
    if (rad < 12.0) rad = 12.0;

    double start = 0.75 * FAN_PI;
    double sweep = 1.5 * FAN_PI;

    cairo_set_line_width(cr, 6.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);

    /* Track */
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.14);
    cairo_arc(cr, cx, cy, rad, start, start + sweep);
    cairo_stroke(cr);

    /* Value arc */
    double frac = is_temp ? (double)(value - 20) / 80.0 : (double)value / 100.0;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;

    if (is_temp) {
        if (value < 55)      cairo_set_source_rgb(cr, 0.18, 0.76, 0.49); /* Green */
        else if (value < 75) cairo_set_source_rgb(cr, 0.96, 0.65, 0.14); /* Amber */
        else                 cairo_set_source_rgb(cr, 0.88, 0.11, 0.14); /* Red */
    } else {
        if (value < 50)      cairo_set_source_rgb(cr, 0.21, 0.52, 0.89); /* Blue */
        else if (value < 85) cairo_set_source_rgb(cr, 0.18, 0.76, 0.49); /* Emerald */
        else                 cairo_set_source_rgb(cr, 0.93, 0.20, 0.23); /* High */
    }
    if (frac > 0.005) {
        cairo_arc(cr, cx, cy, rad, start, start + sweep * frac);
        cairo_stroke(cr);
    }

    /* Center numeric label */
    char txt[16];
    if (is_temp) {
        if (value > 0) snprintf(txt, sizeof(txt), "%d°C", value);
        else snprintf(txt, sizeof(txt), "--");
    } else {
        snprintf(txt, sizeof(txt), "%d%%", value);
    }

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 17.0);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, txt, &ext);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.95);
    cairo_move_to(cr, cx - ext.width * 0.5 - ext.x_bearing,
                  cy - ext.height * 0.5 - ext.y_bearing);
    cairo_show_text(cr, txt);
}

static void draw_cpu_dial(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer d) {
    draw_arc_dial(a, cr, w, h, ((AppState *)d)->tel.cpu, true);
}
static void draw_gpu_dial(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer d) {
    draw_arc_dial(a, cr, w, h, ((AppState *)d)->tel.gpu, true);
}
static void draw_f1_dial(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer d) {
    draw_arc_dial(a, cr, w, h, ((AppState *)d)->tel.fan1_duty, false);
}
static void draw_f2_dial(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer d) {
    draw_arc_dial(a, cr, w, h, ((AppState *)d)->tel.fan2_duty, false);
}

static void draw_history(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data) {
    AppState *st = (AppState *)data;
    bool dark = is_dark_widget(GTK_WIDGET(area));
    GdkRGBA fg;
    gtk_widget_get_color(GTK_WIDGET(area), &fg);

    rounded_rect(cr, 0.5, 0.5, w - 1.0, h - 1.0, 8.0);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, dark ? 0.04 : 0.03);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.14);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    double dash[] = { 4.0, 4.0 };
    cairo_set_dash(cr, dash, 2, 0.0);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 10.0);

    for (int t = 40; t <= 100; t += 20) {
        double y = h - ((double)t / 110.0) * h;
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.14);
        cairo_move_to(cr, 0.0, y);
        cairo_line_to(cr, (double)w, y);
        cairo_stroke(cr);

        char lbl[16];
        snprintf(lbl, sizeof(lbl), "%d°C", t);
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.52);
        cairo_move_to(cr, 8.0, y - 3.0);
        cairo_show_text(cr, lbl);
    }
    cairo_set_dash(cr, NULL, 0, 0.0);

    /* Legend */
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 10.5);
    cairo_set_source_rgb(cr, 0.21, 0.52, 0.89);
    cairo_move_to(cr, w - 102.0, 15.0);
    cairo_show_text(cr, "CPU");
    cairo_set_source_rgb(cr, 0.96, 0.65, 0.14);
    cairo_move_to(cr, w - 58.0, 15.0);
    cairo_show_text(cr, "GPU");

    if (st->hist_count < 2) return;

    double step_x = (double)(w - 16) / (double)(HISTORY_LEN - 1);
    const int *series[2] = { st->gpu_hist, st->cpu_hist };
    double cols[2][3] = { { 0.96, 0.65, 0.14 }, { 0.21, 0.52, 0.89 } };

    for (int s = 0; s < 2; s++) {
        cairo_new_path(cr);
        double first_x = 8.0;
        for (int i = 0; i < st->hist_count; i++) {
            double x = 8.0 + (double)i * step_x;
            double v = clamp_int(series[s][i], 0, 110);
            double y = h - (v / 110.0) * h;
            if (i == 0) {
                first_x = x;
                cairo_move_to(cr, x, y);
            } else {
                cairo_line_to(cr, x, y);
            }
        }
        double last_x = 8.0 + (double)(st->hist_count - 1) * step_x;
        cairo_set_source_rgb(cr, cols[s][0], cols[s][1], cols[s][2]);
        cairo_set_line_width(cr, 2.0);
        cairo_stroke_preserve(cr);

        cairo_line_to(cr, last_x, (double)h);
        cairo_line_to(cr, first_x, (double)h);
        cairo_close_path(cr);
        cairo_pattern_t *grad = cairo_pattern_create_linear(0, 0, 0, h);
        cairo_pattern_add_color_stop_rgba(grad, 0.0, cols[s][0], cols[s][1], cols[s][2], 0.22);
        cairo_pattern_add_color_stop_rgba(grad, 1.0, cols[s][0], cols[s][1], cols[s][2], 0.0);
        cairo_set_source(cr, grad);
        cairo_fill(cr);
        cairo_pattern_destroy(grad);
    }
}

static void draw_curve(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data) {
    AppState *st = (AppState *)data;
    GdkRGBA fg;
    gtk_widget_get_color(GTK_WIDGET(area), &fg);

    rounded_rect(cr, 0.5, 0.5, w - 1.0, h - 1.0, 8.0);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.03);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.14);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    double ml = 36.0, mb = 24.0, mr = 14.0, mt = 14.0;
    double gw = w - ml - mr;
    double gh = h - mt - mb;
    if (gw < 20.0 || gh < 20.0) return;

    double dash[] = { 3.0, 4.0 };
    cairo_set_dash(cr, dash, 2, 0.0);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 10.0);

    for (int d = 25; d <= 100; d += 25) {
        double y = mt + gh - ((double)d / 100.0) * gh;
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.15);
        cairo_move_to(cr, ml, y);
        cairo_line_to(cr, ml + gw, y);
        cairo_stroke(cr);

        char lbl[16];
        snprintf(lbl, sizeof(lbl), "%d%%", d);
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.55);
        cairo_move_to(cr, 6.0, y + 3.0);
        cairo_show_text(cr, lbl);
    }
    for (int t = 30; t <= 90; t += 20) {
        double x = ml + ((double)t / 100.0) * gw;
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.15);
        cairo_move_to(cr, x, mt);
        cairo_line_to(cr, x, mt + gh);
        cairo_stroke(cr);

        char lbl[16];
        snprintf(lbl, sizeof(lbl), "%d°", t);
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.55);
        cairo_move_to(cr, x - 9.0, h - 7.0);
        cairo_show_text(cr, lbl);
    }
    cairo_set_dash(cr, NULL, 0, 0.0);

    /* Curve fill + line */
    cairo_new_path(cr);
    for (int i = 0; i < CURVE_PTS; i++) {
        double px = ml + (clamp_int(st->curve[i].temp, 0, 100) / 100.0) * gw;
        double py = mt + gh - (clamp_int(st->curve[i].duty, 0, 100) / 100.0) * gh;
        if (i == 0) cairo_move_to(cr, px, py);
        else cairo_line_to(cr, px, py);
    }
    cairo_set_source_rgb(cr, 0.21, 0.52, 0.89);
    cairo_set_line_width(cr, 2.5);
    cairo_stroke_preserve(cr);

    double last_x = ml + (clamp_int(st->curve[CURVE_PTS - 1].temp, 0, 100) / 100.0) * gw;
    double first_x = ml + (clamp_int(st->curve[0].temp, 0, 100) / 100.0) * gw;
    cairo_line_to(cr, last_x, mt + gh);
    cairo_line_to(cr, first_x, mt + gh);
    cairo_close_path(cr);
    cairo_pattern_t *grad = cairo_pattern_create_linear(0, mt, 0, mt + gh);
    cairo_pattern_add_color_stop_rgba(grad, 0.0, 0.21, 0.52, 0.89, 0.24);
    cairo_pattern_add_color_stop_rgba(grad, 1.0, 0.21, 0.52, 0.89, 0.0);
    cairo_set_source(cr, grad);
    cairo_fill(cr);
    cairo_pattern_destroy(grad);

    /* Curve nodes */
    for (int i = 0; i < CURVE_PTS; i++) {
        double px = ml + (clamp_int(st->curve[i].temp, 0, 100) / 100.0) * gw;
        double py = mt + gh - (clamp_int(st->curve[i].duty, 0, 100) / 100.0) * gh;
        cairo_arc(cr, px, py, 4.5, 0.0, 2.0 * FAN_PI);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr, 0.21, 0.52, 0.89);
        cairo_set_line_width(cr, 2.0);
        cairo_stroke(cr);
    }

    /* Live operating point */
    int hot = st->tel.cpu > st->tel.gpu ? st->tel.cpu : st->tel.gpu;
    int duty = st->tel.fan1_duty > st->tel.fan2_duty ? st->tel.fan1_duty : st->tel.fan2_duty;
    if (hot > 0) {
        double cx = ml + (clamp_int(hot, 0, 100) / 100.0) * gw;
        double cy = mt + gh - (clamp_int(duty, 0, 100) / 100.0) * gh;
        cairo_arc(cr, cx, cy, 5.5, 0.0, 2.0 * FAN_PI);
        cairo_set_source_rgb(cr, 0.88, 0.11, 0.14);
        cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_set_line_width(cr, 2.0);
        cairo_stroke(cr);
    }
}

static int calc_curve_duty(const AppState *st, int temp) {
    if (temp <= st->curve[0].temp) return st->curve[0].duty;
    if (temp >= st->curve[CURVE_PTS - 1].temp) return st->curve[CURVE_PTS - 1].duty;
    for (int i = 0; i < CURVE_PTS - 1; i++) {
        int t1 = st->curve[i].temp, p1 = st->curve[i].duty;
        int t2 = st->curve[i + 1].temp, p2 = st->curve[i + 1].duty;
        if (temp >= t1 && temp < t2) {
            if (t2 == t1) return p1;
            double frac = (double)(temp - t1) / (double)(t2 - t1);
            return clamp_int((int)lround(p1 + (p2 - p1) * frac), 0, 100);
        }
    }
    return 100;
}

static void sync_slider_ui(AppState *st, int d1, int d2) {
    st->block_ui_signals = true;
    gtk_range_set_value(GTK_RANGE(st->slider_f1), (double)d1);
    gtk_range_set_value(GTK_RANGE(st->slider_f2), (double)d2);
    char b[16];
    snprintf(b, sizeof(b), "%d%%", d1);
    gtk_label_set_text(GTK_LABEL(st->lbl_f1), b);
    snprintf(b, sizeof(b), "%d%%", d2);
    gtk_label_set_text(GTK_LABEL(st->lbl_f2), b);
    st->block_ui_signals = false;
}

static void update_status_badge(AppState *st) {
    static int s_last_state = -1;
    int cur_state = (st->has_direct_io && !st->locked_down) ? 0
                  : (st->locked_down ? 1 : 2);
    if (cur_state == s_last_state) return;
    s_last_state = cur_state;

    gtk_widget_remove_css_class(st->status_badge, "fan-ok");
    gtk_widget_remove_css_class(st->status_badge, "fan-warn");
    gtk_widget_remove_css_class(st->status_badge, "fan-lock");

    if (cur_state == 0) {
        gtk_label_set_text(GTK_LABEL(st->status_badge), "Connected");
        gtk_widget_add_css_class(st->status_badge, "fan-ok");
        gtk_widget_set_visible(st->unlock_btn, FALSE);
    } else if (cur_state == 1) {
        gtk_label_set_text(GTK_LABEL(st->status_badge), "Secure Boot Active");
        gtk_widget_add_css_class(st->status_badge, "fan-lock");
        gtk_button_set_label(GTK_BUTTON(st->unlock_btn), "Secure Boot Help");
        gtk_widget_set_visible(st->unlock_btn, TRUE);
    } else {
        gtk_label_set_text(GTK_LABEL(st->status_badge), "Read-Only");
        gtk_widget_add_css_class(st->status_badge, "fan-warn");
        gtk_button_set_label(GTK_BUTTON(st->unlock_btn), "Unlock Control");
        gtk_widget_set_visible(st->unlock_btn, TRUE);
    }
}

static void update_mode_buttons(AppState *st) {
    int active = (st->mode == MODE_CURVE) ? 3 : (int)st->mode;
    for (int i = 0; i < 4; i++) {
        if (i == active) gtk_widget_add_css_class(st->btn_mode[i], "fan-mode-active");
        else gtk_widget_remove_css_class(st->btn_mode[i], "fan-mode-active");
    }
    gtk_widget_set_visible(st->custom_panel, st->mode == MODE_CUSTOM || st->mode == MODE_CURVE);
}

static void set_mode(AppState *st, FanMode mode, bool user_action) {
    if (user_action && st->locked_down) {
        show_banner(st, "Secure Boot blocks raw EC access. Disable Secure Boot in BIOS (F2) to control fans.", true);
        return;
    }
    st->mode = mode;
    update_mode_buttons(st);

    if (mode == MODE_AUTO) {
        st->ring_fill = 0;
        st->ring_idx = 0;
        int hot = st->tel.cpu > st->tel.gpu ? st->tel.cpu : st->tel.gpu;
        int target = calc_curve_duty(st, hot);
        if (target < 15) target = 0;
        st->auto_duty = target;
        if (user_action && st->has_direct_io)
            write_fan_speed(st, 0, target);
        sync_slider_ui(st, target, target);
    } else if (mode == MODE_MAX) {
        if (st->has_direct_io && !write_fan_speed(st, 0, 100))
            show_banner(st, "Failed to write fan speed. Check permissions or unlock control.", true);
        else
            hide_banner(st);
        sync_slider_ui(st, 100, 100);
    } else if (mode == MODE_QUIET) {
        if (st->has_direct_io && !write_fan_speed(st, 0, 0))
            show_banner(st, "Failed to write fan speed. Check permissions or unlock control.", true);
        else
            hide_banner(st);
        sync_slider_ui(st, 0, 0);
    } else if (mode == MODE_CUSTOM && user_action && st->has_direct_io) {
        int val = (int)lround(gtk_range_get_value(GTK_RANGE(st->slider_f1)));
        write_fan_speed(st, 0, val);
    }
}

static void do_firmware_reset(AppState *st) {
    if (st->locked_down) {
        show_banner(st, "Secure Boot blocks EC access. Disable Secure Boot in BIOS (F2) to reset.", true);
        return;
    }
    if (write_fan_reset(st)) {
        st->mode = MODE_AUTO;
        update_mode_buttons(st);
        show_banner(st, "Fans restored to laptop EC firmware automatic control.", false);
    } else {
        show_banner(st, "Could not reset EC firmware. Click Unlock Control to grant permission.", true);
    }
}

static gboolean flush_fan_cb(gpointer data) {
    AppState *st = (AppState *)data;
    st->write_id = 0;
    if (!st->has_direct_io || st->locked_down) return G_SOURCE_REMOVE;
    bool ok = true;
    if (st->pending_both) {
        ok = write_fan_speed(st, 0, st->pending_f1);
    } else {
        ok = write_fan_speed(st, 1, st->pending_f1) && write_fan_speed(st, 2, st->pending_f2);
    }
    if (!ok) show_banner(st, "Failed writing fan speed to EC.", true);
    else hide_banner(st);
    return G_SOURCE_REMOVE;
}

static void schedule_fan_write(AppState *st, bool both, int f1, int f2) {
    st->pending_both = both;
    st->pending_f1 = clamp_int(f1, 0, 100);
    st->pending_f2 = clamp_int(f2, 0, 100);
    if (st->write_id != 0) g_source_remove(st->write_id);
    st->write_id = g_timeout_add(35, flush_fan_cb, st);
}

static const char *temp_status_text(int t) {
    if (t <= 0)  return "Standby";
    if (t < 55)  return "Optimal";
    if (t < 72)  return "Normal";
    if (t < 84)  return "Warm";
    return "High Load";
}

static void update_telemetry_ui(AppState *st) {
    Telemetry prev = st->tel;
    st->tel = poll_telemetry(st);
    update_status_badge(st);

    if (st->tel.cpu != prev.cpu)
        gtk_label_set_text(GTK_LABEL(st->sub_cpu), temp_status_text(st->tel.cpu));
    if (st->tel.gpu != prev.gpu)
        gtk_label_set_text(GTK_LABEL(st->sub_gpu), temp_status_text(st->tel.gpu));

    if (st->tel.fan1_rpm != prev.fan1_rpm || st->tel.fan1_duty != prev.fan1_duty) {
        char b1[32];
        if (st->tel.fan1_rpm > 0) snprintf(b1, sizeof(b1), "%d RPM", st->tel.fan1_rpm);
        else snprintf(b1, sizeof(b1), "%s", st->tel.fan1_duty > 0 ? "Active" : "Standby");
        gtk_label_set_text(GTK_LABEL(st->sub_f1), b1);
    }
    if (st->tel.fan2_rpm != prev.fan2_rpm || st->tel.fan2_duty != prev.fan2_duty) {
        char b2[32];
        if (st->tel.fan2_rpm > 0) snprintf(b2, sizeof(b2), "%d RPM", st->tel.fan2_rpm);
        else snprintf(b2, sizeof(b2), "%s", st->tel.fan2_duty > 0 ? "Active" : "Standby");
        gtk_label_set_text(GTK_LABEL(st->sub_f2), b2);
    }

    /* Push history sample */
    if (st->hist_count < HISTORY_LEN) {
        st->cpu_hist[st->hist_count] = st->tel.cpu;
        st->gpu_hist[st->hist_count] = st->tel.gpu;
        st->hist_count++;
    } else {
        memmove(st->cpu_hist, st->cpu_hist + 1, sizeof(int) * (HISTORY_LEN - 1));
        memmove(st->gpu_hist, st->gpu_hist + 1, sizeof(int) * (HISTORY_LEN - 1));
        st->cpu_hist[HISTORY_LEN - 1] = st->tel.cpu;
        st->gpu_hist[HISTORY_LEN - 1] = st->tel.gpu;
    }

    /* Dynamic auto / curve control */
    if ((st->mode == MODE_AUTO || st->mode == MODE_CURVE) && st->tel.cpu > 0 && st->has_direct_io && !st->locked_down) {
        int hot = st->tel.cpu > st->tel.gpu ? st->tel.cpu : st->tel.gpu;
        st->ring[st->ring_idx] = hot;
        st->ring_idx = (st->ring_idx + 1) % 3;
        if (st->ring_fill < 3) st->ring_fill++;
        int sum = 0;
        for (int i = 0; i < st->ring_fill; i++) sum += st->ring[i];
        int avg = sum / st->ring_fill;

        int target = calc_curve_duty(st, avg);
        if (target < 15) target = 0;

        int diff = target - st->auto_duty;
        int next = st->auto_duty;
        if (diff > 0) {
            int step = avg < 75 ? 2 : 5;
            next = (diff >= step) ? st->auto_duty + step : target;
        } else if (diff < 0) {
            int step = avg < 75 ? 1 : 3;
            next = (-diff >= step) ? st->auto_duty - step : target;
        }
        next = clamp_int(next, 0, 100);
        if (next != st->auto_duty) {
            st->auto_duty = next;
            write_fan_speed(st, 0, next);
            sync_slider_ui(st, next, next);
        }
    }

    int cur_page = st->stack ? gtk_notebook_get_current_page(GTK_NOTEBOOK(st->stack)) : 0;
    if (cur_page == 0) {
        if (st->tel.cpu != prev.cpu)             gtk_widget_queue_draw(st->dial_cpu);
        if (st->tel.gpu != prev.gpu)             gtk_widget_queue_draw(st->dial_gpu);
        if (st->tel.fan1_duty != prev.fan1_duty) gtk_widget_queue_draw(st->dial_f1);
        if (st->tel.fan2_duty != prev.fan2_duty) gtk_widget_queue_draw(st->dial_f2);
        gtk_widget_queue_draw(st->history_area);
    } else if (cur_page == 1) {
        if (st->tel.cpu != prev.cpu || st->tel.gpu != prev.gpu ||
            st->tel.fan1_duty != prev.fan1_duty || st->tel.fan2_duty != prev.fan2_duty)
            gtk_widget_queue_draw(st->curve_area);
    }
}

static void on_page_switched(GtkNotebook *nb, GtkWidget *page, guint page_num, gpointer data) {
    (void)nb; (void)page;
    AppState *st = (AppState *)data;
    if (page_num == 0) {
        gtk_widget_queue_draw(st->dial_cpu);
        gtk_widget_queue_draw(st->dial_gpu);
        gtk_widget_queue_draw(st->dial_f1);
        gtk_widget_queue_draw(st->dial_f2);
        gtk_widget_queue_draw(st->history_area);
    } else if (page_num == 1) {
        gtk_widget_queue_draw(st->curve_area);
    }
}

static gboolean poll_cb(gpointer data) {
    AppState *st = (AppState *)data;
    if (st->window && gtk_widget_get_mapped(st->window))
        update_telemetry_ui(st);
    return G_SOURCE_CONTINUE;
}

static void on_mode_clicked(GtkButton *btn, gpointer data) {
    AppState *st = (AppState *)data;
    int m = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "mode-id"));
    set_mode(st, (FanMode)m, true);
}

static void on_preset_clicked(GtkButton *btn, gpointer data) {
    AppState *st = (AppState *)data;
    int val = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "preset-pct"));
    sync_slider_ui(st, val, val);
    schedule_fan_write(st, true, val, val);
}

static void on_reset_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    do_firmware_reset((AppState *)data);
}

static void on_link_toggled(GtkCheckButton *chk, gpointer data) {
    AppState *st = (AppState *)data;
    st->linked_fans = gtk_check_button_get_active(chk);
    if (st->linked_fans) {
        int v = (int)lround(gtk_range_get_value(GTK_RANGE(st->slider_f1)));
        sync_slider_ui(st, v, v);
    }
}

static void on_slider_f1(GtkRange *r, gpointer data) {
    AppState *st = (AppState *)data;
    if (st->block_ui_signals) return;
    int v1 = clamp_int((int)lround(gtk_range_get_value(r)), 0, 100);
    int v2 = st->linked_fans ? v1 : clamp_int((int)lround(gtk_range_get_value(GTK_RANGE(st->slider_f2))), 0, 100);
    sync_slider_ui(st, v1, v2);
    schedule_fan_write(st, st->linked_fans, v1, v2);
}

static void on_slider_f2(GtkRange *r, gpointer data) {
    AppState *st = (AppState *)data;
    if (st->block_ui_signals) return;
    int v2 = clamp_int((int)lround(gtk_range_get_value(r)), 0, 100);
    int v1 = st->linked_fans ? v2 : clamp_int((int)lround(gtk_range_get_value(GTK_RANGE(st->slider_f1))), 0, 100);
    sync_slider_ui(st, v1, v2);
    schedule_fan_write(st, st->linked_fans, v1, v2);
}

static int cmp_curve_pt(const void *a, const void *b) {
    const CurvePoint *pa = (const CurvePoint *)a;
    const CurvePoint *pb = (const CurvePoint *)b;
    return pa->temp - pb->temp;
}

static void read_curve_from_spins(AppState *st) {
    for (int i = 0; i < CURVE_PTS; i++) {
        st->curve[i].temp = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(st->spin_t[i]));
        st->curve[i].duty = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(st->spin_d[i]));
    }
    qsort(st->curve, CURVE_PTS, sizeof(CurvePoint), cmp_curve_pt);
    gtk_widget_queue_draw(st->curve_area);
}

static void on_spin_changed(GtkSpinButton *sb, gpointer data) {
    (void)sb;
    read_curve_from_spins((AppState *)data);
}

static void load_curve_preset(AppState *st, const CurvePoint pts[CURVE_PTS]) {
    for (int i = 0; i < CURVE_PTS; i++) {
        st->curve[i] = pts[i];
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(st->spin_t[i]), pts[i].temp);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(st->spin_d[i]), pts[i].duty);
    }
    gtk_widget_queue_draw(st->curve_area);
}

static void on_preset_silent(GtkButton *b, gpointer d) {
    (void)b;
    static const CurvePoint pts[CURVE_PTS] = { {55,0},{65,0},{75,30},{85,60},{90,85},{95,100} };
    load_curve_preset((AppState *)d, pts);
}
static void on_preset_balanced(GtkButton *b, gpointer d) {
    (void)b;
    static const CurvePoint pts[CURVE_PTS] = { {50,0},{58,20},{66,40},{74,60},{82,80},{88,100} };
    load_curve_preset((AppState *)d, pts);
}
static void on_preset_aggr(GtkButton *b, gpointer d) {
    (void)b;
    static const CurvePoint pts[CURVE_PTS] = { {40,20},{50,40},{60,60},{70,80},{80,95},{85,100} };
    load_curve_preset((AppState *)d, pts);
}

static void on_apply_curve(GtkButton *b, gpointer d) {
    (void)b;
    AppState *st = (AppState *)d;
    read_curve_from_spins(st);
    st->mode = MODE_CURVE;
    update_mode_buttons(st);
    show_banner(st, "Custom dynamic fan curve activated.", false);
}

static void on_unlock_clicked(GtkButton *b, gpointer d) {
    (void)b;
    AppState *st = (AppState *)d;
    if (st->locked_down) {
        show_banner(st, "UEFI Secure Boot blocks raw EC access (Kernel Lockdown). Tap F2 at boot -> set Supervisor Password (Acer) -> disable Secure Boot -> F10.", true);
        return;
    }
    if (!st->has_cli) {
        show_banner(st, "fan-control CLI binary not found in /usr/bin or /usr/local/bin.", true);
        return;
    }
    /* Security: only grant capability to root-owned system-installed binary */
    struct stat sb;
    if (strcmp(st->cli_path, "/usr/bin/fan-control") != 0 &&
        strcmp(st->cli_path, "/usr/local/bin/fan-control") != 0) {
        show_banner(st, "Install the package to /usr/bin or /usr/local/bin before unlocking EC access.", true);
        return;
    }
    if (stat(st->cli_path, &sb) != 0 || sb.st_uid != 0 || (sb.st_mode & 0022) != 0) {
        show_banner(st, "Refusing to grant capability to non-root-owned or writable binary.", true);
        return;
    }

    char *argv[] = { "/usr/bin/pkexec", "/usr/sbin/setcap", "cap_sys_rawio+ep", st->cli_path, NULL };
    if (run_cmd_capture(argv, NULL, 0) == 0) {
        hide_banner(st);
        update_telemetry_ui(st);
    } else {
        show_banner(st, "Authorization canceled or failed.", true);
    }
}

static gboolean on_key_pressed(GtkEventControllerKey *ctrl, guint keyval,
                               guint keycode, GdkModifierType state, gpointer data) {
    (void)ctrl; (void)keycode;
    AppState *st = (AppState *)data;
    if ((state & GDK_CONTROL_MASK) && (keyval == GDK_KEY_q || keyval == GDK_KEY_Q)) {
        gtk_window_close(GTK_WINDOW(st->window));
        return TRUE;
    }
    switch (keyval) {
    case GDK_KEY_1: set_mode(st, MODE_AUTO, true); return TRUE;
    case GDK_KEY_2: set_mode(st, MODE_MAX, true); return TRUE;
    case GDK_KEY_3: set_mode(st, MODE_QUIET, true); return TRUE;
    case GDK_KEY_4: set_mode(st, MODE_CUSTOM, true); return TRUE;
    case GDK_KEY_r:
    case GDK_KEY_R: do_firmware_reset(st); return TRUE;
    case GDK_KEY_Escape: gtk_window_close(GTK_WINDOW(st->window)); return TRUE;
    default: return FALSE;
    }
}

static void install_css(GdkDisplay *display) {
    static const char *css =
        ".fan-card { border: 1px solid alpha(currentColor, 0.14); border-radius: 10px; "
        "  background-color: alpha(currentColor, 0.04); padding: 10px 12px; }"
        ".fan-title { font-weight: 700; font-size: 1.05em; }"
        ".fan-section-title { font-weight: 600; }"
        ".fan-dim { opacity: 0.68; }"
        ".fan-small { font-size: 0.85em; }"
        ".fan-pill { border-radius: 99px; padding: 2px 10px; font-size: 0.82em; font-weight: 600; }"
        ".fan-ok { color: #2ec27e; background-color: alpha(#2ec27e, 0.16); }"
        ".fan-warn { color: #e5a50a; background-color: alpha(#e5a50a, 0.16); }"
        ".fan-lock { color: #e01b24; background-color: alpha(#e01b24, 0.16); }"
        ".fan-mode { padding: 10px 12px; border-radius: 8px; }"
        ".fan-mode-active { outline: 2px solid @theme_selected_bg_color; outline-offset: -1px; "
        "  background-color: alpha(@theme_selected_bg_color, 0.18); }"
        ".fan-error { background-color: alpha(#e01b24, 0.14); color: #e01b24; "
        "  border: 1px solid alpha(#e01b24, 0.35); border-radius: 8px; padding: 8px 12px; }"
        ".fan-info { background-color: alpha(#2ec27e, 0.14); color: #26a269; "
        "  border: 1px solid alpha(#2ec27e, 0.35); border-radius: 8px; padding: 8px 12px; }";

    GtkCssProvider *p = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(p, css);
#else
    gtk_css_provider_load_from_data(p, css, -1);
#endif
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(p),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(p);
}

static GtkWidget *make_metric_card(const char *label, GtkWidget **out_dial, GtkWidget **out_sub,
                                   GtkDrawingAreaDrawFunc fn, AppState *st) {
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(card, "fan-card");
    gtk_widget_set_hexpand(card, TRUE);

    GtkWidget *lbl = gtk_label_new(label);
    gtk_widget_add_css_class(lbl, "fan-small");
    gtk_widget_add_css_class(lbl, "fan-dim");

    GtkWidget *dial = gtk_drawing_area_new();
    gtk_widget_set_size_request(dial, 92, 92);
    gtk_widget_set_halign(dial, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(dial), fn, st, NULL);

    GtkWidget *sub = gtk_label_new("Standby");
    gtk_widget_add_css_class(sub, "fan-small");
    gtk_widget_add_css_class(sub, "fan-section-title");

    gtk_box_append(GTK_BOX(card), lbl);
    gtk_box_append(GTK_BOX(card), dial);
    gtk_box_append(GTK_BOX(card), sub);

    *out_dial = dial;
    *out_sub = sub;
    return card;
}

static GtkWidget *make_mode_btn(const char *title, const char *sub, int mode_id, AppState *st) {
    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "fan-mode");
    gtk_widget_set_hexpand(btn, TRUE);
    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *lt = gtk_label_new(title);
    gtk_widget_add_css_class(lt, "fan-section-title");
    GtkWidget *ls = gtk_label_new(sub);
    gtk_widget_add_css_class(ls, "fan-small");
    gtk_widget_add_css_class(ls, "fan-dim");
    gtk_box_append(GTK_BOX(vb), lt);
    gtk_box_append(GTK_BOX(vb), ls);
    gtk_button_set_child(GTK_BUTTON(btn), vb);
    g_object_set_data(G_OBJECT(btn), "mode-id", GINT_TO_POINTER(mode_id));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_mode_clicked), st);
    return btn;
}

static void on_activate(GtkApplication *app, gpointer data) {
    AppState *st = (AppState *)data;
    if (st->window) {
        gtk_window_present(GTK_WINDOW(st->window));
        return;
    }

    apply_portal_color_scheme();

    static const CurvePoint defaults[CURVE_PTS] = {
        {50, 0}, {58, 20}, {66, 40}, {74, 60}, {82, 80}, {88, 100}
    };
    memcpy(st->curve, defaults, sizeof(defaults));
    st->linked_fans = true;
    st->mode = MODE_AUTO;
    st->locked_down = is_kernel_locked_down();
    find_cli_binary(st);

    st->window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(st->window), "Fan Control");
    gtk_window_set_default_size(GTK_WINDOW(st->window), 700, 620);
    gtk_window_set_default_icon_name(APP_ID);
    gtk_window_set_icon_name(GTK_WINDOW(st->window), APP_ID);
    gtk_widget_set_size_request(st->window, 560, 500);

    install_css(gtk_widget_get_display(st->window));

    /* Clean cross-DE HeaderBar matching Keyboard Backlight */
    GtkWidget *header = gtk_header_bar_new();
    GtkWidget *title_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *title_lbl = gtk_label_new("Fan Control");
    gtk_widget_add_css_class(title_lbl, "fan-title");
    GtkWidget *sub_lbl = gtk_label_new("EC Thermal & Dual Fan Management");
    gtk_widget_add_css_class(sub_lbl, "fan-dim");
    gtk_widget_add_css_class(sub_lbl, "fan-small");
    gtk_box_append(GTK_BOX(title_box), title_lbl);
    gtk_box_append(GTK_BOX(title_box), sub_lbl);
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), title_box);

    st->status_badge = gtk_label_new("Checking…");
    gtk_widget_add_css_class(st->status_badge, "fan-pill");
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), st->status_badge);

    st->unlock_btn = gtk_button_new_with_label("Unlock Control");
    g_signal_connect(st->unlock_btn, "clicked", G_CALLBACK(on_unlock_clicked), st);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), st->unlock_btn);

    gtk_window_set_titlebar(GTK_WINDOW(st->window), header);

    /* View switcher (Dashboard / Curve Editor) */
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(outer, 16);
    gtk_widget_set_margin_end(outer, 16);
    gtk_widget_set_margin_top(outer, 10);
    gtk_widget_set_margin_bottom(outer, 14);

    st->info_revealer = gtk_revealer_new();
    st->info_label = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(st->info_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(st->info_label), 0.0f);
    gtk_revealer_set_child(GTK_REVEALER(st->info_revealer), st->info_label);
    gtk_revealer_set_reveal_child(GTK_REVEALER(st->info_revealer), FALSE);
    gtk_box_append(GTK_BOX(outer), st->info_revealer);

    GtkWidget *notebook = gtk_notebook_new();
    st->stack = notebook;
    gtk_widget_set_vexpand(notebook, TRUE);
    g_signal_connect(notebook, "switch-page", G_CALLBACK(on_page_switched), st);

    /* ── Tab 1: Dashboard ── */
    GtkWidget *dash_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(dash_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    GtkWidget *dash = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(dash, 6);
    gtk_widget_set_margin_end(dash, 6);
    gtk_widget_set_margin_top(dash, 10);
    gtk_widget_set_margin_bottom(dash, 6);

    /* 4 Arc Gauges */
    GtkWidget *gauges = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(gauges), 10);
    gtk_grid_set_column_homogeneous(GTK_GRID(gauges), TRUE);
    gtk_grid_attach(GTK_GRID(gauges), make_metric_card("CPU TEMP", &st->dial_cpu, &st->sub_cpu, draw_cpu_dial, st), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(gauges), make_metric_card("GPU TEMP", &st->dial_gpu, &st->sub_gpu, draw_gpu_dial, st), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(gauges), make_metric_card("CPU FAN",  &st->dial_f1,  &st->sub_f1,  draw_f1_dial,  st), 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(gauges), make_metric_card("GPU FAN",  &st->dial_f2,  &st->sub_f2,  draw_f2_dial,  st), 3, 0, 1, 1);
    gtk_box_append(GTK_BOX(dash), gauges);

    /* 4 Mode Cards */
    GtkWidget *modes_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(modes_card, "fan-card");
    GtkWidget *modes_hdr = gtk_label_new("Operating Mode");
    gtk_widget_add_css_class(modes_hdr, "fan-section-title");
    gtk_label_set_xalign(GTK_LABEL(modes_hdr), 0.0f);
    gtk_box_append(GTK_BOX(modes_card), modes_hdr);

    GtkWidget *mg = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(mg), 8);
    gtk_grid_set_column_spacing(GTK_GRID(mg), 8);
    gtk_grid_set_column_homogeneous(GTK_GRID(mg), TRUE);
    st->btn_mode[0] = make_mode_btn("Automatic", "Dynamic Thermal Curve", MODE_AUTO, st);
    st->btn_mode[1] = make_mode_btn("Maximum",   "100% Full Cooling",     MODE_MAX, st);
    st->btn_mode[2] = make_mode_btn("Quiet",     "Silent Zero RPM (0%)",  MODE_QUIET, st);
    st->btn_mode[3] = make_mode_btn("Custom",    "Manual Sliders & Curve", MODE_CUSTOM, st);
    gtk_grid_attach(GTK_GRID(mg), st->btn_mode[0], 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(mg), st->btn_mode[1], 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(mg), st->btn_mode[2], 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(mg), st->btn_mode[3], 1, 1, 1, 1);
    gtk_box_append(GTK_BOX(modes_card), mg);
    gtk_box_append(GTK_BOX(dash), modes_card);

    /* Custom Manual Controls (hidden unless Custom mode active) */
    st->custom_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(st->custom_panel, "fan-card");

    GtkWidget *presets = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_set_homogeneous(GTK_BOX(presets), TRUE);
    static const int pvals[] = { 25, 50, 75, 100 };
    static const char *plbls[] = { "25%", "50%", "75%", "100%" };
    for (int i = 0; i < 4; i++) {
        GtkWidget *pb = gtk_button_new_with_label(plbls[i]);
        g_object_set_data(G_OBJECT(pb), "preset-pct", GINT_TO_POINTER(pvals[i]));
        g_signal_connect(pb, "clicked", G_CALLBACK(on_preset_clicked), st);
        gtk_box_append(GTK_BOX(presets), pb);
    }
    GtkWidget *rb = gtk_button_new_with_label("Firmware Reset");
    g_signal_connect(rb, "clicked", G_CALLBACK(on_reset_clicked), st);
    gtk_box_append(GTK_BOX(presets), rb);
    gtk_box_append(GTK_BOX(st->custom_panel), presets);

    GtkWidget *sg = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(sg), 6);
    gtk_grid_set_column_spacing(GTK_GRID(sg), 10);

    st->slider_f1 = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_draw_value(GTK_SCALE(st->slider_f1), FALSE);
    gtk_widget_set_hexpand(st->slider_f1, TRUE);
    gtk_range_set_value(GTK_RANGE(st->slider_f1), 40);
    st->lbl_f1 = gtk_label_new("40%");
    gtk_widget_set_size_request(st->lbl_f1, 40, -1);

    st->slider_f2 = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_draw_value(GTK_SCALE(st->slider_f2), FALSE);
    gtk_widget_set_hexpand(st->slider_f2, TRUE);
    gtk_range_set_value(GTK_RANGE(st->slider_f2), 40);
    st->lbl_f2 = gtk_label_new("40%");
    gtk_widget_set_size_request(st->lbl_f2, 40, -1);

    g_signal_connect(st->slider_f1, "value-changed", G_CALLBACK(on_slider_f1), st);
    g_signal_connect(st->slider_f2, "value-changed", G_CALLBACK(on_slider_f2), st);

    gtk_grid_attach(GTK_GRID(sg), gtk_label_new("CPU Fan"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(sg), st->slider_f1, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(sg), st->lbl_f1, 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(sg), gtk_label_new("GPU Fan"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(sg), st->slider_f2, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(sg), st->lbl_f2, 2, 1, 1, 1);
    gtk_box_append(GTK_BOX(st->custom_panel), sg);

    st->chk_link = gtk_check_button_new_with_label("Link fans (sync CPU & GPU speed)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(st->chk_link), TRUE);
    g_signal_connect(st->chk_link, "toggled", G_CALLBACK(on_link_toggled), st);
    gtk_box_append(GTK_BOX(st->custom_panel), st->chk_link);

    gtk_widget_set_visible(st->custom_panel, FALSE);
    gtk_box_append(GTK_BOX(dash), st->custom_panel);

    /* Live Temperature Graph */
    GtkWidget *hist_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(hist_card, "fan-card");
    gtk_widget_set_vexpand(hist_card, TRUE);
    GtkWidget *hhdr = gtk_label_new("Live Temperature Trends (60s)");
    gtk_widget_add_css_class(hhdr, "fan-section-title");
    gtk_label_set_xalign(GTK_LABEL(hhdr), 0.0f);
    st->history_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(st->history_area, -1, 115);
    gtk_widget_set_vexpand(st->history_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(st->history_area), draw_history, st, NULL);
    gtk_box_append(GTK_BOX(hist_card), hhdr);
    gtk_box_append(GTK_BOX(hist_card), st->history_area);
    gtk_box_append(GTK_BOX(dash), hist_card);

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(dash_scroll), dash);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), dash_scroll, gtk_label_new("Dashboard"));

    /* ── Tab 2: Curve Editor ── */
    GtkWidget *curve_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(curve_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    GtkWidget *ctab = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(ctab, 6);
    gtk_widget_set_margin_end(ctab, 6);
    gtk_widget_set_margin_top(ctab, 10);
    gtk_widget_set_margin_bottom(ctab, 6);

    GtkWidget *ccard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(ccard, "fan-card");
    gtk_widget_set_vexpand(ccard, TRUE);
    st->curve_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(st->curve_area, -1, 180);
    gtk_widget_set_vexpand(st->curve_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(st->curve_area), draw_curve, st, NULL);
    gtk_box_append(GTK_BOX(ccard), st->curve_area);
    gtk_box_append(GTK_BOX(ctab), ccard);

    GtkWidget *pcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(pcard, "fan-card");
    GtkWidget *pg = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(pg), 6);
    gtk_grid_set_column_spacing(GTK_GRID(pg), 10);
    gtk_grid_set_column_homogeneous(GTK_GRID(pg), TRUE);
    gtk_grid_attach(GTK_GRID(pg), gtk_label_new("Trigger Temp (°C)"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(pg), gtk_label_new("Fan Speed (%)"), 1, 0, 1, 1);
    for (int i = 0; i < CURVE_PTS; i++) {
        st->spin_t[i] = gtk_spin_button_new_with_range(20, 100, 1);
        st->spin_d[i] = gtk_spin_button_new_with_range(0, 100, 1);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(st->spin_t[i]), st->curve[i].temp);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(st->spin_d[i]), st->curve[i].duty);
        g_signal_connect(st->spin_t[i], "value-changed", G_CALLBACK(on_spin_changed), st);
        g_signal_connect(st->spin_d[i], "value-changed", G_CALLBACK(on_spin_changed), st);
        gtk_grid_attach(GTK_GRID(pg), st->spin_t[i], 0, i + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(pg), st->spin_d[i], 1, i + 1, 1, 1);
    }
    gtk_box_append(GTK_BOX(pcard), pg);

    GtkWidget *prow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_set_homogeneous(GTK_BOX(prow), TRUE);
    GtkWidget *bs = gtk_button_new_with_label("Silent");
    GtkWidget *bb = gtk_button_new_with_label("Balanced");
    GtkWidget *ba = gtk_button_new_with_label("Aggressive");
    GtkWidget *bap = gtk_button_new_with_label("Apply Curve");
    gtk_widget_add_css_class(bap, "suggested-action");
    g_signal_connect(bs, "clicked", G_CALLBACK(on_preset_silent), st);
    g_signal_connect(bb, "clicked", G_CALLBACK(on_preset_balanced), st);
    g_signal_connect(ba, "clicked", G_CALLBACK(on_preset_aggr), st);
    g_signal_connect(bap, "clicked", G_CALLBACK(on_apply_curve), st);
    gtk_box_append(GTK_BOX(prow), bs);
    gtk_box_append(GTK_BOX(prow), bb);
    gtk_box_append(GTK_BOX(prow), ba);
    gtk_box_append(GTK_BOX(prow), bap);
    gtk_box_append(GTK_BOX(pcard), prow);
    gtk_box_append(GTK_BOX(ctab), pcard);

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(curve_scroll), ctab);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), curve_scroll, gtk_label_new("Curve Editor"));

    gtk_box_append(GTK_BOX(outer), notebook);

    GtkWidget *hint = gtk_label_new("Keys: 1 Auto  •  2 Max  •  3 Quiet  •  4 Custom  •  R Reset  •  Esc Quit");
    gtk_widget_add_css_class(hint, "fan-dim");
    gtk_widget_add_css_class(hint, "fan-small");
    gtk_label_set_xalign(GTK_LABEL(hint), 1.0f);
    gtk_box_append(GTK_BOX(outer), hint);

    gtk_window_set_child(GTK_WINDOW(st->window), outer);

    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), st);
    gtk_widget_add_controller(st->window, keys);

    update_mode_buttons(st);
    update_telemetry_ui(st);
    st->poll_id = g_timeout_add(1000, poll_cb, st);
    gtk_window_present(GTK_WINDOW(st->window));
}

int main(int argc, char **argv) {
    if (argc > 1 && (strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "--version") == 0)) {
        printf("fan-gui %s\n", APP_VERSION);
        return 0;
    }

    AppState st;
    memset(&st, 0, sizeof(st));

    /* Avoid loading Vulkan/LLVM/NVIDIA/Intel GPU shader stacks (~130+ MB RSS)
       for a simple thermal utility; also keeps hybrid dGPU asleep.
       Users can still override by setting GSK_RENDERER explicitly. */
    setenv("GSK_RENDERER", "cairo", 0);

    GtkApplication *app = gtk_application_new(APP_ID, G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &st);
    int rc = g_application_run(G_APPLICATION(app), argc, argv);

    if (st.write_id != 0) g_source_remove(st.write_id);
    if (st.poll_id != 0) g_source_remove(st.poll_id);
    g_object_unref(app);
    return rc;
}
