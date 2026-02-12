// SPDX-License-Identifier: MIT
/*
 * nautilus-swipe.c — Chrome-style two-finger swipe back/forward for Nautilus
 *
 * LD_PRELOAD library that adds touchpad horizontal swipe gesture to
 * GNOME Files (Nautilus) for back/forward navigation, with a visual
 * arrow indicator similar to Chrome's overscroll navigation.
 *
 * How it works:
 *   1. Intercepts g_application_run() to hook into Nautilus startup
 *   2. On each new window, injects a GtkEventControllerScroll (capture phase)
 *   3. Tracks horizontal two-finger scroll (touchpad) displacement
 *   4. Shows a sliding arrow indicator at the window edge during the gesture
 *   5. Synthesizes Alt+Left / Alt+Right via /dev/uinput on threshold
 *
 * Nautilus 49 handles back/forward via GtkShortcutController (not GAction),
 * so we must synthesize actual keyboard events rather than activating actions.
 *
 * Direction convention (matches Chrome):
 *   Content scrolls RIGHT (dx < 0) → BACK    → left-edge indicator
 *   Content scrolls LEFT  (dx > 0) → FORWARD → right-edge indicator
 *   This works correctly with both natural and traditional scrolling.
 *
 * Build:
 *   make
 *
 * Test:
 *   LD_PRELOAD=./libnautilus-swipe.so nautilus
 *
 * Install:
 *   ./setup.sh
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <math.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <gtk/gtk.h>
#include <adwaita.h>

/* ── Debug logging (set NAUTILUS_SWIPE_DEBUG=1 to enable) ─────── */

static int debug_enabled = -1;

__attribute__((format(printf, 1, 2)))
static void dbg(const char *fmt, ...)
{
    if (debug_enabled < 0)
        debug_enabled = (getenv("NAUTILUS_SWIPE_DEBUG") != NULL);
    if (!debug_enabled)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

/* ── Tuning constants ──────────────────────────────────────────── */

#define SWIPE_THRESHOLD     100.0   /* accumulated px to trigger navigation */
#define DEAD_ZONE           10.0    /* px before locking direction */
#define DIR_LOCK_RATIO      1.5     /* lock horizontal if |dy|/|dx| < this */

#define INDICATOR_RADIUS    20.0    /* circle radius */
#define INDICATOR_EDGE_PAD  16.0    /* distance from edge when fully visible */

/* Animation */
#define ANIM_SPEED          0.25    /* exponential decay per frame */
#define ANIM_EPSILON        0.005   /* stop threshold */

/* Colors — GNOME blue accent */
#define CLR_ACTIVE_R  0.208
#define CLR_ACTIVE_G  0.518
#define CLR_ACTIVE_B  0.894

#define CLR_INACTIVE_R  0.45
#define CLR_INACTIVE_G  0.45
#define CLR_INACTIVE_B  0.45

/* ── uinput key synthesis ──────────────────────────────────────── */

static int uinput_fd = -1;

static int
uinput_setup(void)
{
    if (uinput_fd >= 0)
        return 0;

    uinput_fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (uinput_fd < 0) {
        dbg("uinput: cannot open /dev/uinput: %m\n");
        return -1;
    }

    if (ioctl(uinput_fd, UI_SET_EVBIT, EV_KEY) < 0 ||
        ioctl(uinput_fd, UI_SET_EVBIT, EV_SYN) < 0 ||
        ioctl(uinput_fd, UI_SET_KEYBIT, KEY_LEFTALT) < 0 ||
        ioctl(uinput_fd, UI_SET_KEYBIT, KEY_LEFT) < 0 ||
        ioctl(uinput_fd, UI_SET_KEYBIT, KEY_RIGHT) < 0) {
        dbg("uinput: ioctl setup failed: %m\n");
        close(uinput_fd);
        uinput_fd = -1;
        return -1;
    }

    struct uinput_setup setup = {
        .id   = { .bustype = BUS_VIRTUAL },
        .name = "nautilus-swipe-vkbd",
    };
    if (ioctl(uinput_fd, UI_DEV_SETUP, &setup) < 0 ||
        ioctl(uinput_fd, UI_DEV_CREATE) < 0) {
        dbg("uinput: device creation failed: %m\n");
        close(uinput_fd);
        uinput_fd = -1;
        return -1;
    }

    /* Give the kernel a moment to register the device */
    usleep(50000);
    dbg("uinput: virtual keyboard created\n");
    return 0;
}

static void
emit_event(int type, int code, int value)
{
    struct input_event ev = {
        .type  = type,
        .code  = code,
        .value = value,
    };
    if (write(uinput_fd, &ev, sizeof(ev)) < 0)
        dbg("uinput: write failed: %m\n");
}

static void
send_key_combo(int modifier, int key)
{
    if (uinput_setup() < 0)
        return;

    emit_event(EV_KEY, modifier, 1);  /* mod down */
    emit_event(EV_SYN, SYN_REPORT, 0);
    emit_event(EV_KEY, key, 1);       /* key down */
    emit_event(EV_SYN, SYN_REPORT, 0);
    emit_event(EV_KEY, key, 0);       /* key up */
    emit_event(EV_SYN, SYN_REPORT, 0);
    emit_event(EV_KEY, modifier, 0);  /* mod up */
    emit_event(EV_SYN, SYN_REPORT, 0);
}

/* ── Per-window swipe state ────────────────────────────────────── */

typedef struct {
    GtkWidget *window;
    GtkWidget *indicator;       /* full-window transparent overlay */

    /* Gesture tracking */
    double     acc_dx;          /* accumulated horizontal scroll */
    double     acc_dy;          /* accumulated vertical scroll */
    gboolean   active;          /* between scroll-begin and scroll-end */
    gboolean   dir_locked;      /* direction decided */
    gboolean   is_horizontal;   /* locked as horizontal gesture */

    /* Visual state (used by draw and animation) */
    double     progress;        /* |acc_dx| / threshold, 0..inf */
    int        direction;       /* -1 = back (left), +1 = forward (right) */
    double     vis_progress;    /* smoothed progress for drawing */
    double     vis_opacity;     /* current opacity (0..1) */

    /* Release animation */
    guint      tick_id;
    gboolean   animating;
    gboolean   navigated;       /* TRUE if threshold was met on release */
} SwipeState;

/* ── Indicator drawing ─────────────────────────────────────────── */

static void
draw_indicator(GtkDrawingArea *area, cairo_t *cr,
               int width, int height, gpointer data)
{
    (void)area;
    SwipeState *s = data;

    if (s->vis_opacity < 0.01 || s->direction == 0)
        return;

    double p   = fmin(s->vis_progress, 1.3);
    double r   = INDICATOR_RADIUS * (1.0 + 0.08 * fmin(p, 1.0));
    double pad = INDICATOR_EDGE_PAD;
    double cy  = height / 2.0;
    double cx;

    double slide = (pad + 2.0 * r) * fmin(p, 1.0);

    if (s->direction < 0) {
        cx = -r + slide;
    } else {
        cx = width + r - slide;
    }

    double opacity = s->vis_opacity;
    double t = fmin(p, 1.0);

    double cr_r = CLR_INACTIVE_R + (CLR_ACTIVE_R - CLR_INACTIVE_R) * t;
    double cr_g = CLR_INACTIVE_G + (CLR_ACTIVE_G - CLR_INACTIVE_G) * t;
    double cr_b = CLR_INACTIVE_B + (CLR_ACTIVE_B - CLR_INACTIVE_B) * t;

    /* Drop shadow */
    cairo_arc(cr, cx + 1.0, cy + 2.0, r + 2.0, 0, 2.0 * G_PI);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.12 * opacity);
    cairo_fill(cr);

    /* Circle */
    cairo_arc(cr, cx, cy, r, 0, 2.0 * G_PI);
    double circle_alpha = (0.45 + 0.50 * t) * opacity;
    cairo_set_source_rgba(cr, cr_r, cr_g, cr_b, circle_alpha);
    cairo_fill(cr);

    /* Arrow chevron */
    double as = r * 0.5;
    double ad = (s->direction < 0) ? -1.0 : 1.0;

    cairo_set_line_width(cr, 2.5);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (0.75 + 0.25 * t) * opacity);

    cairo_move_to(cr, cx - ad * as * 0.35, cy - as * 0.7);
    cairo_line_to(cr, cx + ad * as * 0.50, cy);
    cairo_line_to(cr, cx - ad * as * 0.35, cy + as * 0.7);
    cairo_stroke(cr);
}

/* ── Release animation (tick callback) ─────────────────────────── */

static gboolean
animation_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    (void)widget; (void)clock;
    SwipeState *s = data;

    s->vis_progress *= (1.0 - ANIM_SPEED);
    s->vis_opacity  *= (1.0 - ANIM_SPEED * 1.5);

    gtk_widget_queue_draw(s->indicator);

    if (s->vis_opacity < ANIM_EPSILON) {
        s->vis_progress = 0;
        s->vis_opacity  = 0;
        s->direction    = 0;
        s->animating    = FALSE;
        s->tick_id      = 0;
        gtk_widget_set_visible(s->indicator, FALSE);
        return G_SOURCE_REMOVE;
    }

    return G_SOURCE_CONTINUE;
}

static void
start_release_animation(SwipeState *s)
{
    if (s->tick_id != 0)
        return;
    s->animating = TRUE;
    s->tick_id = gtk_widget_add_tick_callback(
        s->indicator, animation_tick, s, NULL);
}

/* ── Scroll event handlers ─────────────────────────────────────── */

static void
on_scroll_begin(GtkEventControllerScroll *ctrl, gpointer data)
{
    (void)ctrl;
    SwipeState *s = data;

    if (s->tick_id) {
        gtk_widget_remove_tick_callback(s->indicator, s->tick_id);
        s->tick_id = 0;
    }
    gtk_widget_set_visible(s->indicator, FALSE);

    s->acc_dx        = 0;
    s->acc_dy        = 0;
    s->active        = TRUE;
    s->dir_locked    = FALSE;
    s->is_horizontal = FALSE;
    s->progress      = 0;
    s->direction     = 0;
    s->vis_progress  = 0;
    s->vis_opacity   = 0;
    s->animating     = FALSE;
    s->navigated     = FALSE;
}

static gboolean
on_scroll(GtkEventControllerScroll *ctrl,
          double dx, double dy, gpointer data)
{
    (void)ctrl;
    SwipeState *s = data;
    if (!s->active)
        return FALSE;

    s->acc_dx += dx;
    s->acc_dy += dy;

    if (!s->dir_locked) {
        double adx = fabs(s->acc_dx);
        double ady = fabs(s->acc_dy);

        if (adx > DEAD_ZONE || ady > DEAD_ZONE) {
            s->dir_locked    = TRUE;
            s->is_horizontal = (adx > ady * (1.0 / DIR_LOCK_RATIO));
        }

        if (!s->dir_locked)
            return FALSE;
    }

    if (!s->is_horizontal)
        return FALSE;

    double adx  = fabs(s->acc_dx);
    s->progress = adx / SWIPE_THRESHOLD;
    s->direction = (s->acc_dx < 0) ? -1 : (s->acc_dx > 0) ? 1 : 0;

    s->vis_progress = s->progress;
    s->vis_opacity  = fmin(1.0, s->progress * 2.5);

    gtk_widget_set_visible(s->indicator, TRUE);
    gtk_widget_queue_draw(s->indicator);

    return FALSE;
}

static void
on_scroll_end(GtkEventControllerScroll *ctrl, gpointer data)
{
    (void)ctrl;
    SwipeState *s = data;

    if (!s->active)
        return;

    s->active = FALSE;

    if (s->is_horizontal && s->progress >= 1.0 && s->direction != 0) {
        int arrow = (s->direction < 0) ? KEY_LEFT : KEY_RIGHT;
        dbg("navigate: %s\n", (s->direction < 0) ? "back" : "forward");
        send_key_combo(KEY_LEFTALT, arrow);
        s->navigated = TRUE;
    }

    if (s->vis_opacity > ANIM_EPSILON) {
        start_release_animation(s);
    } else {
        gtk_widget_set_visible(s->indicator, FALSE);
    }
}

/* ── Window setup ──────────────────────────────────────────────── */

static void
on_window_map(GtkWidget *widget, gpointer data)
{
    (void)data;
    GtkWindow *window = GTK_WINDOW(widget);

    if (!ADW_IS_APPLICATION_WINDOW(window))
        return;

    GtkWidget *content = adw_application_window_get_content(
        ADW_APPLICATION_WINDOW(window));
    if (!content)
        return;

    dbg("setup: window=%p content=%s\n", (void *)window,
        G_OBJECT_TYPE_NAME(content));

    SwipeState *s = g_new0(SwipeState, 1);
    s->window = GTK_WIDGET(window);

    /* Wrap content in GtkOverlay */
    g_object_ref(content);
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), NULL);

    GtkWidget *overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(overlay), content);
    g_object_unref(content);

    /* Create indicator drawing area (full-window, passthrough) */
    s->indicator = gtk_drawing_area_new();
    gtk_widget_set_can_target(s->indicator, FALSE);
    gtk_widget_set_can_focus(s->indicator, FALSE);
    gtk_widget_set_hexpand(s->indicator, TRUE);
    gtk_widget_set_vexpand(s->indicator, TRUE);
    gtk_widget_set_visible(s->indicator, FALSE);
    gtk_drawing_area_set_draw_func(
        GTK_DRAWING_AREA(s->indicator), draw_indicator, s, NULL);

    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), s->indicator);

    adw_application_window_set_content(
        ADW_APPLICATION_WINDOW(window), overlay);

    /* Add scroll controller to the window (capture phase) */
    GtkEventController *ctrl = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    gtk_event_controller_set_propagation_phase(ctrl, GTK_PHASE_CAPTURE);

    g_signal_connect(ctrl, "scroll-begin", G_CALLBACK(on_scroll_begin), s);
    g_signal_connect(ctrl, "scroll",       G_CALLBACK(on_scroll), s);
    g_signal_connect(ctrl, "scroll-end",   G_CALLBACK(on_scroll_end), s);

    gtk_widget_add_controller(GTK_WIDGET(window), ctrl);

    g_object_set_data_full(G_OBJECT(window), "nautilus-swipe-state", s, g_free);

    /* One-time setup — disconnect */
    g_signal_handlers_disconnect_by_func(widget, on_window_map, data);
}

static void
on_window_added(GtkApplication *app, GtkWindow *window, gpointer data)
{
    (void)app; (void)data;
    g_signal_connect(window, "map", G_CALLBACK(on_window_map), NULL);
}

/* ── g_application_run interposition ───────────────────────────── */

typedef int (*real_g_application_run_fn)(GApplication *, int, char **);

int
g_application_run(GApplication *app, int argc, char **argv)
{
    real_g_application_run_fn real_run =
        (real_g_application_run_fn)dlsym(RTLD_NEXT, "g_application_run");

    if (!real_run) {
        dbg("cannot resolve g_application_run\n");
        return 1;
    }

    const char *app_id = g_application_get_application_id(app);
    dbg("g_application_run: app_id=%s\n", app_id ? app_id : "(null)");

    if (app_id && strcmp(app_id, "org.gnome.Nautilus") == 0 &&
        GTK_IS_APPLICATION(app)) {
        dbg("hooking Nautilus window-added\n");
        g_signal_connect(app, "window-added",
                         G_CALLBACK(on_window_added), NULL);
    }

    return real_run(app, argc, argv);
}
