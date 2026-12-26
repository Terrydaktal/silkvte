/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <vte/vte.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

void vte_terminal_set_xfce_smooth_scroll_output(VteTerminal*, gboolean, guint, guint, guint);
void vte_terminal_set_xfce_smooth_scroll_wheel(VteTerminal*, gboolean, double, guint, guint);

/* Only the replay executable supplies synthetic presentation timestamps.
 * The latency tests use the unmodified clock and real GTK ticks. */
static gint64 presentation;

gint64
gdk_frame_clock_get_frame_time(GdkFrameClock* clock)
{
        static gint64 (*real_time)(GdkFrameClock*);
        if (!real_time)
                real_time = dlsym(RTLD_NEXT, "gdk_frame_clock_get_frame_time");
        return presentation ? presentation : real_time(clock);
}

static void
pump(gint64 usec)
{
        gint64 end = g_get_monotonic_time() + usec;
        do {
                if (!g_main_context_iteration(NULL, FALSE))
                        g_usleep(400);
        } while (g_get_monotonic_time() < end);
}

static GtkWidget*
show(VteTerminal* term)
{
        GtkWidget* window = gtk_offscreen_window_new();
        gtk_container_add(GTK_CONTAINER(window), GTK_WIDGET(term));
        vte_terminal_set_size(term, 90, 44);
        GtkRequisition size;
        gtk_widget_show(GTK_WIDGET(term));
        gtk_widget_get_preferred_size(GTK_WIDGET(term), NULL, &size);
        gtk_widget_set_size_request(GTK_WIDGET(term), size.width, size.height);
        gtk_widget_show_all(window);
        pump(50000);
        g_assert_cmpint(vte_terminal_get_row_count(term), ==, 44);
        g_assert_cmpint(vte_terminal_get_column_count(term), ==, 90);
        return window;
}

static cairo_surface_t*
snapshot(GtkWidget* widget)
{
        int scale = gtk_widget_get_scale_factor(widget);
        cairo_surface_t* image = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                gtk_widget_get_allocated_width(widget) * scale,
                gtk_widget_get_allocated_height(widget) * scale);
        cairo_surface_set_device_scale(image, scale, scale);
        cairo_t* cr = cairo_create(image);
        gtk_widget_draw(widget, cr);
        cairo_destroy(cr);
        cairo_surface_flush(image);
        g_assert_cmpint(cairo_surface_status(image), ==, CAIRO_STATUS_SUCCESS);
        return image;
}

static const unsigned char*
scanline(cairo_surface_t* image, int y)
{
        g_assert_cmpint(y, >=, 0);
        g_assert_cmpint(y, <, cairo_image_surface_get_height(image));
        return cairo_image_surface_get_data(image) + y * cairo_image_surface_get_stride(image);
}

/* Find one rigid translation for the entire unchanged part of the page.
 * Include blank rows and compare every pixel, including both margins. */
static int
displacement(cairo_surface_t* before, cairo_surface_t* now, int y, int height, int low, int high)
{
        int stride = cairo_image_surface_get_stride(before);
        for (int offset = low; offset <= high; ++offset) {
                if (memcmp(scanline(before, y), scanline(now, y - offset), stride * height) == 0)
                        return offset;
        }
        return -1;
}

typedef struct {
        char const* file;
        int rows, stable_end, hz, acceleration, deceleration, lag;
} Replay;

static char*
decode(char const* frame)
{
        GString* out = g_string_new("");
        for (; *frame; frame++) {
                if (*frame == '\n')
                        g_string_append_c(out, '\r');
                g_string_append_c(out, *frame == '~' ? '\033' : *frame);
        }
        return g_string_free(out, FALSE);
}

/* A viewer repaint can replace the entire pane, with alternating sparse
 * results, wrapped metadata and a stationary two-line status region. */
static char*
viewer_frame(int shift, gboolean stripe)
{
        GString* out = g_string_new("\033[?2026h\033[H");
        for (int r = 0; r < 42; ++r) {
                int n = r + shift;
                g_string_append_printf(out, "\033[%d;1H\033[2K", r + 1);
                if (n % 5)
                        g_string_append_printf(out, "%s%03d \033[0m%.*s",
                                n % 2 ? "\033[48;2;17;42;27m" : "\033[48;2;35;28;44m",
                                n, 8 + n % 32, "Viewer output with long wrapped metadata");
                if (stripe)
                        g_string_append_printf(out, "\033[60G\033[48;2;255;%d;0m    \033[0m", n);
        }
        g_string_append(out, "\033[43;1HWorking\033[44;1H> prompt\033[44;3H\033[?2026l");
        return g_string_free(out, FALSE);
}

static void
replay(gconstpointer data)
{
        const Replay* spec = data;
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, spec->acceleration, spec->deceleration, spec->lag);
        GtkWidget* window = show(term);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term);
        GtkBorder padding;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &padding);
        int top = scale * padding.top;
        int distance = spec->rows * h;
        g_autofree char* first = NULL;
        g_autofree char* second = NULL;
        if (spec->file) {
                g_autofree char* path = g_build_filename(g_getenv("SCROLL_FIXTURES"), spec->file, NULL);
                g_autofree char* contents = NULL;
                g_assert_true(g_file_get_contents(path, &contents, NULL, NULL));
                g_auto(GStrv) frames = g_strsplit(g_strchomp(contents), "\n---\n", -1);
                g_assert_cmpint(g_strv_length(frames), ==, 2);
                first = decode(frames[0]);
                second = decode(frames[1]);
        } else {
                first = viewer_frame(0, FALSE);
                second = viewer_frame(spec->rows, FALSE);
        }
        vte_terminal_feed(term, first, -1);
        pump(100000);
        presentation = g_get_monotonic_time();
        cairo_surface_t* before = snapshot(widget);
        vte_terminal_feed(term, second, -1);
        pump(85000);
        gint64 const start = presentation;
        int last = 0, steps = 0, peak = 0, previous = 0, surge = 0;
        for (int tick = 0; tick <= 5 * spec->hz; ++tick) {
                presentation = start + (gint64)tick * G_USEC_PER_SEC / spec->hz;
                cairo_surface_t* now = snapshot(widget);
                int offset = displacement(before, now, top + distance,
                                          spec->stable_end * h - distance, last, distance);
                if (offset < 0)
                        g_error("Split or reversal at frame %d, previous displacement %d", tick, last);
                int delta = offset - last;
                if (tick) {
                        peak = MAX(peak, delta);
                        surge = MAX(surge, ABS(delta - previous));
                } else {
                        /* One atomic repaint must start intact even above the continuous lag limit. */
                        g_assert_cmpint(offset, ==, 0);
                }
                previous = delta;
                steps += delta > 0;
                last = offset;
                cairo_surface_destroy(now);
                if (offset == distance)
                        break;
        }
        g_test_message("%d Hz, %d steps, peak %d px/frame, largest speed change %d px/frame", spec->hz, steps, peak, surge);
        g_assert_cmpint(last, ==, distance);
        g_assert_cmpint(steps, >=, 3);
        if (spec->acceleration == 50 && spec->deceleration == 70) {
                g_assert_cmpint(peak * spec->hz, <=, 16 * distance + spec->hz);
                g_assert_cmpint(surge, <=, 2 + 600 * distance / (spec->hz * spec->hz));
        }
        cairo_surface_destroy(before);
        presentation = 0;
        gtk_widget_destroy(window);
}

typedef struct {
        int lag, step;
} Stream;

/* Unlike one large redraw, sustained small updates must not build an
 * unbounded backlog. Compare against the original page during every update. */
static void
continuous(gconstpointer data)
{
        const Stream* stream = data;
        int lag = stream->lag;
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, lag);
        GtkWidget* window = show(term);
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &pad);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term);
        int y = scale * pad.top + 15 * h;
        g_autofree char* start = viewer_frame(0, FALSE);
        vte_terminal_feed(term, start, -1);
        pump(90000);
        presentation = g_get_monotonic_time();
        cairo_surface_t* before = snapshot(widget);
        int last = 0;
        for (int i = stream->step; i <= 14; i += stream->step) {
                presentation += 8333;
                g_autofree char* frame = viewer_frame(i, FALSE);
                vte_terminal_feed(term, frame, -1);
                pump(42000);
                cairo_surface_t* image = snapshot(widget);
                last = displacement(before, image, y, 26 * h, last, i * h);
                g_assert_cmpint(last, >=, MAX(0, i - lag) * h);
                g_assert_cmpint(last, <, i * h);
                cairo_surface_destroy(image);
        }
        presentation += 2000000;
        cairo_surface_t* final = snapshot(widget);
        g_assert_cmpint(displacement(before, final, y, 26 * h, last, 14 * h), ==, 14 * h);
        cairo_surface_destroy(final);
        cairo_surface_destroy(before);
        presentation = 0;
        gtk_widget_destroy(window);
}

static GtkWidget*
history(VteTerminal* term)
{
        vte_terminal_set_scrollback_lines(term, 1000);
        vte_terminal_set_enable_fallback_scrolling(term, TRUE);
        vte_terminal_set_scroll_unit_is_pixels(term, FALSE);
        GtkWidget* window = show(term);
        g_autoptr(GString) lines = g_string_new("");
        for (int i = 0; i < 500; ++i)
                g_string_append_printf(lines, "line %04d  repeated output for movement checks\r\n", i);
        vte_terminal_feed(term, lines->str, lines->len);
        pump(150000);
        g_assert_cmpfloat(gtk_adjustment_get_value(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(term))), >, 400.);
        return window;
}

static void
scroll(VteTerminal* term, GdkScrollDirection direction, double delta, gboolean stop)
{
        GtkWidget* widget = GTK_WIDGET(term);
        GdkSeat* seat = gdk_display_get_default_seat(gtk_widget_get_display(widget));
        g_autoptr(GdkEvent) event = gdk_event_new(GDK_SCROLL);
        event->scroll.window = g_object_ref(gtk_widget_get_window(widget));
        event->scroll.x = event->scroll.y = 10;
        event->scroll.direction = direction;
        event->scroll.delta_y = delta;
        event->scroll.is_stop = stop;
        gdk_event_set_device(event, gdk_seat_get_pointer(seat));
        /* A smooth axis with no mouse source follows GTK's precision path. */
        if (direction == GDK_SCROLL_SMOOTH)
                gdk_event_set_source_device(event, gdk_seat_get_keyboard(seat));
        g_assert_true(gtk_widget_event(widget, event));
}

static void
gesture(gconstpointer data)
{
        int settle = GPOINTER_TO_INT(data);
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        vte_terminal_set_xfce_smooth_scroll_wheel(term, TRUE, 10., 155, settle);
        GtkWidget* window = history(term);
        GtkAdjustment* adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(term));
        double start = gtk_adjustment_get_value(adj);
        /* 44 lines gives five rows per unit. Apply increasing deltas and
         * then reverse, leaving the view part way through a row. */
        double deltas[] = {-.05, -.1, -.25, .12};
        double expected = start;
        for (guint i = 0; i < G_N_ELEMENTS(deltas); i++) {
                scroll(term, GDK_SCROLL_SMOOTH, deltas[i], FALSE);
                expected += 5 * deltas[i];
                pump(42000);
                g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adj), expected, .001);
        }
        gboolean explicit_stop = settle != 200;
        if (explicit_stop)
                scroll(term, GDK_SCROLL_SMOOTH, 0., TRUE);
        gint64 start_time = g_get_monotonic_time();
        double target = start - 1.;
        while (gtk_adjustment_get_value(adj) < target && g_get_monotonic_time() - start_time < 700000) {
                double prior = gtk_adjustment_get_value(adj);
                pump(3000);
                g_assert_cmpfloat(gtk_adjustment_get_value(adj), >=, prior);
        }
        gint64 elapsed = (g_get_monotonic_time() - start_time) / 1000;
        g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adj), target, 1e-7);
        g_assert_cmpint(elapsed, >=, settle - 16 + (explicit_stop ? 0 : 35));
        g_assert_cmpint(elapsed, <=, settle + (explicit_stop ? 100 : 180));
        gtk_widget_destroy(window);
}

typedef struct {
        double lines;
        int count, duration;
} Wheel;

static void
wheel(gconstpointer data)
{
        const Wheel* spec = data;
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        vte_terminal_set_xfce_smooth_scroll_wheel(term, TRUE, spec->lines, spec->duration, 200);
        GtkWidget* window = history(term);
        GtkAdjustment* adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(term));
        double start = gtk_adjustment_get_value(adj);
        for (int direction = -1; direction <= 1; direction += 2) {
                double previous = gtk_adjustment_get_value(adj);
                double target = direction < 0 ? start - spec->lines * spec->count : start;
                for (int i = 0; i < spec->count; i++)
                        scroll(term, direction < 0 ? GDK_SCROLL_UP : GDK_SCROLL_DOWN, 0, FALSE);
                gint64 begin = g_get_monotonic_time();
                gboolean fractional = FALSE;
                while (fabs(previous - target) > 1e-7 && g_get_monotonic_time() - begin < 1000000) {
                        pump(2000);
                        double value = gtk_adjustment_get_value(adj);
                        g_assert_cmpfloat(direction * (value - previous), >=, 0.);
                        g_assert_cmpfloat(direction * (target - value), >=, 0.);
                        fractional |= fabs(round(value) - value) > 1e-7;
                        previous = value;
                }
                g_assert_true(fractional);
                g_assert_cmpfloat_with_epsilon(previous, target, 1e-7);
                gint64 elapsed = (g_get_monotonic_time() - begin) / 1000;
                g_assert_cmpint(elapsed, >=, spec->duration - 20);
                g_assert_cmpint(elapsed, <=, spec->duration + 120);
        }
        gtk_widget_destroy(window);
}

typedef struct {
        GtkAdjustment* adj;
        gint64 request, first, last;
        unsigned samples, dropped;
        double position, speed, peak, surge;
        gint64 intervals[256];
} Motion;

static void
measure(GdkFrameClock* clock, Motion* stats)
{
        gint64 now = gdk_frame_clock_get_frame_time(clock);
        double pos = gtk_adjustment_get_value(stats->adj);
        if (fabs(pos - stats->position) < 1e-7)
                return;
        g_assert_cmpfloat(pos, <, stats->position);
        if (!stats->first)
                stats->first = g_get_monotonic_time();
        if (stats->last) {
                gint64 dt = now - stats->last;
                g_assert_cmpint(dt, >, 0);
                g_assert_cmpuint(stats->samples, <, G_N_ELEMENTS(stats->intervals));
                stats->intervals[stats->samples++] = dt;
                double speed = (stats->position - pos) * G_USEC_PER_SEC / dt;
                stats->peak = MAX(stats->peak, speed);
                stats->surge = MAX(stats->surge, fabs(stats->speed - speed));
                stats->speed = speed;
                stats->dropped += dt > 25000;
        }
        stats->position = pos;
        stats->last = now;
}

static int
compare_interval(const void* a, const void* b)
{
        gint64 x = *(const gint64*)a, y = *(const gint64*)b;
        return (x > y) - (x < y);
}

static void
steady_wheel(void)
{
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        vte_terminal_set_xfce_smooth_scroll_wheel(term, TRUE, 10., 155, 200);
        GtkWidget* window = history(term);
        GdkFrameClock* frame_clock = gtk_widget_get_frame_clock(window);
        Motion m = {.adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(term))};
        double start = m.position = gtk_adjustment_get_value(m.adj);
        gulong handler = g_signal_connect(frame_clock, "after-paint", G_CALLBACK(measure), &m);
        clock_t cpu = clock();
        m.request = g_get_monotonic_time();
        for (int i = 0; i < 20; i++) {
                scroll(term, GDK_SCROLL_UP, 0, FALSE);
                pump(50000);
        }
        pump(250000);
        double cpu_ms = (clock() - cpu) * 1000. / CLOCKS_PER_SEC;
        g_signal_handler_disconnect(frame_clock, handler);
        g_assert_cmpfloat_with_epsilon(m.position, start - 200., 1e-7);
        g_assert_cmpuint(m.samples, >=, 45);
        qsort(m.intervals, m.samples, sizeof(gint64), compare_interval);
        gint64 p95 = m.intervals[m.samples * 95 / 100];
        gint64 response = m.first - m.request;
        g_test_message("latency %.1f ms, CPU %.1f ms, p95 %.1f ms, long frames %u/%u, "
                       "peak %.1f rows/s, max change %.1f rows/s", response / 1000., cpu_ms,
                       p95 / 1000., m.dropped, m.samples, m.peak, m.surge);
        /* Xvfb's nominal 60 Hz clock. Allow occasional scheduling delays,
         * but fail on regular missed ticks, whole notches or large surges. */
        g_assert_cmpint(response, <, 85000);
        g_assert_cmpfloat(cpu_ms, <, 500.);
        g_assert_cmpint(p95, <, 35000);
        g_assert_cmpuint(m.dropped * 10, <=, m.samples);
        g_assert_cmpfloat(m.peak, <, 390.);
        g_assert_cmpfloat(m.surge, <, 190.);
        gtk_widget_destroy(window);
}

/* Follow a coded stripe even after the original viewport is long gone.
 * Every scanline, including the join to the outgoing strip, must be part
 * of the same grid. The fixed status and prompt follow the stripe. */
static int
viewer_position(GtkWidget* widget, int h, int x, int top)
{
        cairo_surface_t* image = snapshot(widget);
        int position = -1, initial = -1;
        for (int y = 0; y < 42 * h; ++y) {
                guint32 rgb = ((const guint32*)scanline(image, top + y))[x];
                g_assert_cmphex(rgb & 0xff00ff, ==, 0xff0000);
                int row = (rgb >> 8) & 255;
                if (!y)
                        initial = row;
                if (position == -1 && row != initial)
                        position = row * h - y;
                if (position >= 0)
                        g_assert_cmpint(row, ==, (position + y) / h);
        }
        cairo_surface_destroy(image);
        g_assert_cmpint(position, >, 0);
        return position;
}

static void
viewer_scroll_run(int direction, const int* reports, int count, int step)
{
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, 20);
        vte_terminal_set_xfce_smooth_scroll_wheel(term, TRUE, step, 155, 200);
        GtkWidget* window = show(term);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term);
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &pad);
        int x = scale * (pad.left + 60 * vte_terminal_get_char_width(term));
        vte_terminal_feed(term, "\033[?1049h\033[?25l\033[?1002h\033[?1006h", -1);
        int first = direction > 0 ? 10 : 190;
        int previous = first * h, speed = 0, peak = 0, surge = 0;
        gint64 start = g_get_monotonic_time();
        int last_report = reports[count - 1];
        int samples = last_report + 66;
        g_autofree gint64* draw_times = g_new(gint64, samples);
        int next = 0;
        for (int tick = -6; tick < samples - 6; ++tick) {
                presentation = start + tick * G_USEC_PER_SEC / 180;
                if (tick == -6 || (next < count && tick == reports[next])) {
                        if (tick >= 0) {
                                scroll(term, direction > 0 ? GDK_SCROLL_DOWN : GDK_SCROLL_UP, 0., FALSE);
                                first += direction * step;
                                ++next;
                        }
                        g_autofree char* text = viewer_frame(first, TRUE);
                        vte_terminal_feed(term, text, -1);
                        pump(45000);
                }
                gint64 draw_start = g_get_monotonic_time();
                int current = viewer_position(widget, h, x, pad.top * scale);
                draw_times[tick + 6] = g_get_monotonic_time() - draw_start;
                int travel = direction * (current - previous);
                g_assert_cmpint(travel, >=, 0);
                /* After accelerating, a continuous run should not stop at
                 * the end of each group and restart at the next one. */
                if (tick >= 4 && tick <= last_report)
                        g_assert_cmpint(travel, >, 0);
                g_assert_cmpint(direction * (first * h - current), >=, 0);
                peak = MAX(peak, travel);
                surge = MAX(surge, ABS(travel - speed));
                speed = travel;
                previous = current;
        }
        g_test_message("180 Hz, peak %d px/frame, largest speed change %d px/frame", peak, surge);
        qsort(draw_times, samples, sizeof(gint64), compare_interval);
        gint64 p95 = draw_times[samples * 95 / 100];
        g_test_message("Offscreen draw and pixel scan p95 %.2f ms", p95 / 1000.);
        g_assert_cmpint(p95, <, G_USEC_PER_SEC / 180);
        g_assert_cmpint(previous, ==, first * h);
        g_assert_cmpint(peak, <, 3 * h);
        g_assert_cmpint(surge, <, h);
        presentation = 0;
        gtk_widget_destroy(window);
}

static void
viewer_scroll(gconstpointer data)
{
        /* 18 ten-row notches at 30/s on a simulated 180 Hz clock. */
        int reports[18];
        for (int i = 0; i < 18; ++i)
                reports[i] = 6 * i;
        viewer_scroll_run(GPOINTER_TO_INT(data), reports, G_N_ELEMENTS(reports), 10);
}

static void
viewer_grouped_scroll(gconstpointer data)
{
        /* Nine-row reports in groups separated by 200–222 ms, sampled
         * from a tmux scrollback session and rounded to 180 Hz ticks. */
        static const int reports[] = {0, 4, 7, 47, 50, 53, 89, 93, 96, 100, 136, 140, 142, 146};
        viewer_scroll_run(GPOINTER_TO_INT(data), reports, G_N_ELEMENTS(reports), 9);
}

/* Compare the updated grid with a fresh raster of the same terminal.
 * The highlight stays on row 20 while the underlying text moves both ways.
 * Its colours, the background of a space and the cursor are deliberately
 * invisible to the scroll matcher's text fingerprints. */
static void
viewer_row_damage(void)
{
        VteTerminal* cached = VTE_TERMINAL(vte_terminal_new());
        vte_terminal_set_xfce_smooth_scroll_output(cached, TRUE, 50, 70, 20);
        vte_terminal_set_xfce_smooth_scroll_wheel(cached, TRUE, 9., 155, 200);
        GtkWidget* window = show(cached);
        const char* setup = "\033[?1049h\033[?1002h\033[?1006h";
        vte_terminal_feed(cached, setup, -1);
        presentation = g_get_monotonic_time();
        for (int step = 0; step < 8; ++step) {
                g_autoptr(GString) text = g_string_new("");
                if (step < 3) {
                        if (step)
                                scroll(cached, step == 1 ? GDK_SCROLL_DOWN : GDK_SCROLL_UP, 0., FALSE);
                        for (int r = 1; r <= 44; ++r)
                                g_string_append_printf(text, "\033[%d;1H\033[2K%srow %02d\033[0m"
                                                       "\033[34G%s \033[0m", r,
                                                       r == 20 ? "\033[1;7m" : "",
                                                       r + (step == 1 ? 9 : 0),
                                                       r == 27 ? "\033[44m" : "");
                        g_string_append_printf(text, "\033[?25h\033[%d;3H", 5 + step);
                } else if (step == 3) {
                        g_string_append(text, "\033[?25l\033[27;34H\033[42m \033[0m");
                } else if (step == 4) {
                        g_string_append(text, "\033[18;5H\033[4mZ\033[0m");
                } else if (step == 5) {
                        GdkRGBA fg = {0.8, 0.4, 0.1, 1.};
                        vte_terminal_set_color_foreground(cached, &fg);
                } else if (step == 6) {
                        vte_terminal_select_all(cached);
                } else {
                        vte_terminal_unselect_all(cached);
                }
                if (text->len)
                        vte_terminal_feed(cached, text->str, text->len);
                pump(50000);
                cairo_surface_destroy(snapshot(GTK_WIDGET(cached)));
                presentation += 500000;
                cairo_surface_t* actual = snapshot(GTK_WIDGET(cached));
                /* Drop both the raster and the row cache. The full paint
                 * also supplies the starting image for the next update. */
                vte_terminal_set_xfce_smooth_scroll_output(cached, FALSE, 50, 70, 20);
                vte_terminal_set_xfce_smooth_scroll_output(cached, TRUE, 50, 70, 20);
                cairo_surface_t* expected = snapshot(GTK_WIDGET(cached));
                int height = cairo_image_surface_get_height(expected);
                g_test_message("Comparing viewer update %d", step);
                g_assert_cmpint(displacement(expected, actual, 0, height, 0, 0), ==, 0);
                cairo_surface_destroy(actual);
                cairo_surface_destroy(expected);
        }
        presentation = 0;
        gtk_widget_destroy(window);
}

/* Wait for each cursor move before writing the next one. This forces
 * separate PTY reads and processing passes even on a very fast machine. */
static void
scroll_pty_input(void)
{
        g_autoptr(GError) error = NULL;
        g_autoptr(VtePty) pty = vte_pty_new_sync(VTE_PTY_DEFAULT, NULL, &error);
        g_assert_no_error(error);
        int fd = ioctl(vte_pty_get_fd(pty), TIOCGPTPEER, O_RDWR | O_NOCTTY);
        g_assert_cmpint(fd, >=, 0);
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        vte_terminal_set_xfce_smooth_scroll_wheel(term, TRUE, 10., 600, 200);
        GtkWidget* window = history(term);
        vte_terminal_set_pty(term, pty);
        vte_terminal_set_scroll_on_output(term, FALSE);
        GdkFrameClock* clock = gtk_widget_get_frame_clock(window);
        scroll(term, GDK_SCROLL_UP, 0., FALSE);
        pump(80000);
        unsigned bursts = 0;
        const int replies = 3;
        for (int i = 0; i < 5; ++i) {
                gint64 frame = gdk_frame_clock_get_frame_counter(clock);
                gint64 end = g_get_monotonic_time() + 200000;
                while (gdk_frame_clock_get_frame_counter(clock) == frame && g_get_monotonic_time() < end)
                        pump(500);
                frame = gdk_frame_clock_get_frame_counter(clock);
                for (int j = 0; j < replies; ++j) {
                        glong col = 0;
                        int target = 5 + i * replies + j;
                        g_autofree char* reply = g_strdup_printf("\033[%dG", target);
                        g_assert_cmpint(write(fd, reply, strlen(reply)), ==, strlen(reply));
                        do {
                                g_main_context_iteration(NULL, FALSE);
                                vte_terminal_get_cursor_position(term, &col, NULL);
                        } while (col != target - 1 && g_get_monotonic_time() < end);
                        g_assert_cmpint(col, ==, target - 1);
                }
                if (gdk_frame_clock_get_frame_counter(clock) == frame)
                        ++bursts;
        }
        g_test_message("%u of 5 three-reply bursts processed between frames", bursts);
        g_assert_cmpuint(bursts, >, 0);
        gtk_widget_destroy(window);
        close(fd);
}

static gboolean
record_damage(GtkWidget* widget, cairo_t* cr, int* width)
{
        GdkRectangle clip;
        if (gdk_cairo_get_clip_rectangle(cr, &clip))
                *width = MIN(*width, clip.width);
        return FALSE;
}

static void
viewer_margin(gconstpointer data)
{
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, 20);
        vte_terminal_set_xfce_smooth_scroll_wheel(term, TRUE, 9., 300, 200);
        GtkWidget* window = show(term);
        vte_terminal_feed(term, "\033[?1049h\033[?25l\033[?1002h\033[?1006h", -1);
        g_autofree char* first = viewer_frame(10, FALSE);
        g_autofree char* next = viewer_frame(19, FALSE);
        vte_terminal_feed(term, first, -1);
        // Only the outgoing strip has this coloured space in column 89.
        if (data)
                vte_terminal_feed(term, "\033[2;89H\033[44m \033[0m", -1);
        pump(60000);
        scroll(term, GDK_SCROLL_DOWN, 0., FALSE);
        int width = G_MAXINT;
        g_signal_connect(term, "draw", G_CALLBACK(record_damage), &width);
        vte_terminal_feed(term, next, -1);
        pump(160000);
        int cell = vte_terminal_get_char_width(term);
        g_test_message("Narrowest damage %d px, cell %d px", width, cell);
        g_assert_cmpint(width, <, G_MAXINT);
        if (data)
                g_assert_cmpint(width, >=, 89 * cell);
        else
                g_assert_cmpint(width, <, 70 * cell);
        gtk_widget_destroy(window);
}

/* Sample the same frame on both sides of a wheel repaint. A new target
 * must not change the pixels already on screen, even mid-output. */
static void
viewer_transition(gconstpointer data)
{
        int direction = GPOINTER_TO_INT(data);
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, 20);
        vte_terminal_set_xfce_smooth_scroll_wheel(term, TRUE, 9., 155, 200);
        GtkWidget* window = show(term);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term);
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &pad);
        int x = scale * (pad.left + 60 * vte_terminal_get_char_width(term));
        vte_terminal_feed(term, "\033[?1049h\033[?25l\033[?1002h\033[?1006h", -1);
        gint64 start = g_get_monotonic_time();
        int first = 10, last = first * h;
        int second = direction ? 27 : 3;
        for (int tick = -1; tick <= second + 40; ++tick) {
                /* Miss three presentations in an ongoing 180 Hz burst,
                 * then two adjacent late frames after recovery. */
                if (!direction && ((tick >= 10 && tick <= 12) || tick == 21 || tick == 23))
                        continue;
                presentation = start + tick * G_USEC_PER_SEC / 180;
                if (tick == -1 || tick == 0 || tick == second) {
                        int before = tick < 0 ? last : viewer_position(widget, h, x, pad.top * scale);
                        if (tick == 0 && direction) {
                                first += 18;
                        } else if (tick >= 0) {
                                if (direction) {
                                        g_assert_cmpint(before, >, 10 * h);
                                        g_assert_cmpint(before, <, first * h);
                                }
                                scroll(term, direction < 0 ? GDK_SCROLL_UP : GDK_SCROLL_DOWN, 0., FALSE);
                                first += direction < 0 ? -9 : 9;
                        }
                        g_autofree char* frame = viewer_frame(first, TRUE);
                        vte_terminal_feed(term, frame, -1);
                        pump(45000);
                        g_assert_cmpint(viewer_position(widget, h, x, pad.top * scale), ==, before);
                }
                int pos = viewer_position(widget, h, x, pad.top * scale);
                if (!direction) {
                        g_assert_cmpint(pos, >=, last);
                        g_assert_cmpint(pos - last, <, h);
                }
                last = pos;
        }
        g_assert_cmpint(last, ==, first * h);
        presentation = 0;
        gtk_widget_destroy(window);
}

/* Force a paint between parts of one nine-row reply while the previous
 * notch is still moving. The first two frames establish the baseline. */
typedef enum {
        SPLIT_PAIR, SPLIT_STATUS, SPLIT_THREE, SPLIT_PREFIX, SPLIT_TIMEOUT, SPLIT_BLANK, SPLIT_REPEAT
} SplitKind;
typedef struct {
        const char* name;
        int direction;
        SplitKind kind;
} SplitWheel;

static void
viewer_split_wheel(gconstpointer data)
{
        const SplitWheel* spec = data;
        int direction = spec->direction;
        gboolean timeout = spec->kind == SPLIT_TIMEOUT;
        gboolean edge = spec->kind == SPLIT_BLANK || spec->kind == SPLIT_REPEAT;
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, !timeout, 50, 70, 20);
        vte_terminal_set_xfce_smooth_scroll_wheel(term, TRUE, 9., 155, 200);
        GtkWidget* window = show(term);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term);
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &pad);
        int x = scale * (pad.left + 60 * vte_terminal_get_char_width(term));
        vte_terminal_feed(term, "\033[?1049h\033[?25l\033[?1002h\033[?1006h", -1);
        presentation = g_get_monotonic_time();
        const int initial = edge ? 42 : 40;
        int first = initial;
        const int parts[][5] = {
                [SPLIT_PAIR] = {0, 9, 1, 8},
                [SPLIT_BLANK] = {0, 9, 1, 8},
                [SPLIT_REPEAT] = {0, 9, 1, 8},
                [SPLIT_STATUS] = {0, 9, 1, 0, 8},
                [SPLIT_THREE] = {0, 9, 1, 2, 6},
                [SPLIT_PREFIX] = {0, 9, 1, 8, 0},
                [SPLIT_TIMEOUT] = {0, 9, 1, 8},
        };
        int frames = (spec->kind == SPLIT_PAIR || timeout || edge) ? 4 : 5;
        for (int i = 0; i < frames; ++i) {
                presentation += i == 2 ? 40000 : G_USEC_PER_SEC / 180;
                int before = i ? viewer_position(widget, h, x, pad.top * scale) : first * h;
                if (i == 2) {
                        g_assert_cmpint(direction * (before - initial * h), >, 0);
                        g_assert_cmpint(direction * (first * h - before), >, 0);
                }
                if (i == 1 || i == 2)
                        scroll(term, direction > 0 ? GDK_SCROLL_DOWN : GDK_SCROLL_UP, 0., FALSE);
                first += direction * parts[spec->kind][i];
                g_autofree char* frame = viewer_frame(first, TRUE);
                if (edge && i >= 2) {
                        /* Both parts have the same text on the entering edge.
                         * The first part's placeholder fills in eight rows
                         * inside the second. Keep the coloured test stripe. */
                        char* footer = strstr(frame, "\033[43;1H");
                        g_autofree char* row = g_strdup_printf("\033[%d;1H\033[59X%s",
                                                              direction > 0 ? 42 : 1,
                                                              spec->kind == SPLIT_BLANK ? "" : "...");
                        vte_terminal_feed(term, frame, footer - frame);
                        vte_terminal_feed(term, row, -1);
                        vte_terminal_feed(term, footer, -1);
                } else if (spec->kind == SPLIT_STATUS && i == 3) {
                        vte_terminal_feed(term, "\033[43;1H\033[2KUpdating\033[60G\033[48;2;0;255;0m    \033[0m", -1);
                } else if ((spec->kind == SPLIT_PREFIX || timeout) && i >= 3) {
                        /* A hidden cursor inside the pane marks an unfinished
                         * unsynchronized write. Finish it on the next draw. */
                        char* start = strstr(frame, "\033[H");
                        char* middle = strstr(frame, "\033[22;1H");
                        char* end = strstr(frame, "\033[?2026l");
                        vte_terminal_feed(term, i == 3 ? start : middle,
                                          i == 3 ? middle - start : end - middle);
                } else {
                        vte_terminal_feed(term, frame, -1);
                }
                /* Wait just until the input has been parsed, then force a paint. */
                g_autofree char* cursor = g_strdup_printf("\033[%dG", i + 5);
                vte_terminal_feed(term, cursor, -1);
                glong col = 0;
                gint64 end = g_get_monotonic_time() + 200000;
                do {
                        g_main_context_iteration(NULL, FALSE);
                        vte_terminal_get_cursor_position(term, &col, NULL);
                } while (col != i + 4 && g_get_monotonic_time() < end);
                g_assert_cmpint(col, ==, i + 4);
                g_assert_cmpint(viewer_position(widget, h, x, pad.top * scale), ==, before);
                if (spec->kind == SPLIT_STATUS && i == 3) {
                        /* The stationary status line must update immediately. */
                        cairo_surface_t* image = snapshot(widget);
                        int y = pad.top * scale + 42 * h + h / 2;
                        g_assert_cmphex(((const guint32*)scanline(image, y))[x] & 0xffffff, ==, 0x00ff00);
                        cairo_surface_destroy(image);
                }
        }
        if (timeout)
                pump(55000);
        presentation += 500000;
        if (timeout) {
                /* No suffix arrived. Release the old raster and show exactly
                 * the rows the application actually wrote. */
                cairo_surface_t* image = snapshot(widget);
                for (int row = 0; row < 42; ++row) {
                        int y = pad.top * scale + row * h + h / 2;
                        int n = first + row - (row < 21 ? 0 : 8 * direction);
                        g_assert_cmpint((((const guint32*)scanline(image, y))[x] >> 8) & 255, ==, n);
                }
                cairo_surface_destroy(image);
        } else {
                g_assert_cmpint(viewer_position(widget, h, x, pad.top * scale), ==, first * h);
        }
        presentation = 0;
        gtk_widget_destroy(window);
}

/* A full tmux repaint has no insert/delete command to fall back on. In
 * copy mode the cursor can replace the last character of a line with '$'.
 * Scroll onto that line and back, checking the whole stripe at each step. */
static void
viewer_marker(gconstpointer data)
{
        const char* replacement = data;
        gboolean marker = strcmp(replacement, "x$") == 0;
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_wheel(term, TRUE, 9., 155, 200);
        GtkWidget* window = show(term);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term);
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &pad);
        int x = scale * (pad.left + 60 * vte_terminal_get_char_width(term));
        vte_terminal_feed(term, "\033[?1049h\033[?25l\033[?1002h\033[?1006h", -1);
        presentation = g_get_monotonic_time();
        int previous = 19 * h;
        for (int step = 0; step < 3; ++step) {
                int first = step == 1 ? 10 : 19;
                if (step)
                        scroll(term, step == 1 ? GDK_SCROLL_UP : GDK_SCROLL_DOWN, 0., FALSE);
                g_autoptr(GString) frame = g_string_new("\033[?2026h");
                for (int r = 0; r < 42; ++r) {
                        int n = first + r;
                        g_string_append_printf(frame, "\033[%d;1H\033[2Krow %d\033[60G"
                                               "\033[48;2;255;%d;0m    \033[0m\033[89G%s",
                                               r + 1, n, n, step == 1 && r == 39 ? replacement : "xy");
                }
                g_string_append(frame, "\033[40;90H\033[?2026l");
                vte_terminal_feed(term, frame->str, frame->len);
                pump(45000);
                int start = viewer_position(widget, h, x, pad.top * scale);
                presentation += 80000;
                int mid = viewer_position(widget, h, x, pad.top * scale);
                presentation += 120000;
                int end = viewer_position(widget, h, x, pad.top * scale);
                g_assert_cmpint(end, ==, first * h);
                if (step && marker) {
                        g_assert_cmpint(start, ==, previous);
                        g_assert_cmpint(mid, >, MIN(start, end));
                        g_assert_cmpint(mid, <, MAX(start, end));
                } else {
                        g_assert_cmpint(start, ==, end);
                        g_assert_cmpint(mid, ==, end);
                }
                previous = end;
        }
        presentation = 0;
        gtk_widget_destroy(window);
}

/* Pi's /context picker keeps the highlight centred and updates the
 * position and preview on every key repeat. A stripe on each row must
 * show the new item immediately and stay aligned until the next key. */
static void
picker_navigation(gconstpointer data)
{
        int count = GPOINTER_TO_INT(data);
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, 20);
        GtkWidget* window = show(term);
        GtkWidget* widget = GTK_WIDGET(term);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term);
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &pad);
        int x = scale * (pad.left + 60 * vte_terminal_get_char_width(term));
        presentation = g_get_monotonic_time();
        const int positions[] = {52, 51, 50, 51, 52, 53, 55, 54};
        for (unsigned i = 0; i < G_N_ELEMENTS(positions); ++i) {
                int focus = positions[i];
                g_autoptr(GString) frame = g_string_new("\033[?25l\033[?2026h\033[H╭── List ──╮");
                g_string_append_printf(frame, "\033[2;1H│ %d / 100 blocks\033[4;1H│     Message", focus);
                for (int row = 0; row < count; ++row) {
                        int item = focus - count / 2 + row;
                        gboolean selected = item == focus;
                        /* Repeated blocks move the strongest match from
                         * one side of the selection to the other. */
                        int label = count % 2 && item % 10 < 4 ? item - item % 10 : item;
                        g_string_append_printf(frame, "\033[%d;1H│ %s  Item %d\033[60G"
                                               "\033[48;2;255;%d;0m    \033[0m\033[90G│",
                                               row + 5, selected ? "\033[44m›" : " ", label, item);
                }
                g_string_append_printf(frame, "\033[%d;1H├── Preview %d\033[43;1H│ Keys\033[44;1H╰───╯\033[?2026l",
                                       count + 5, focus);
                vte_terminal_feed(term, frame->str, frame->len);
                pump(45000);
                for (int tick = 0; tick < 6; ++tick) {
                        cairo_surface_t* actual = snapshot(widget);
                        for (int y = 0; y < count * h; ++y) {
                                int item = focus - count / 2 + y / h;
                                int line = pad.top * scale + 4 * h + y;
                                guint32 pixel = ((const guint32*)scanline(actual, line))[x];
                                g_assert_cmphex(pixel & 0xffffff, ==, 0xff0000 | (item << 8));
                        }
                        cairo_surface_destroy(actual);
                        presentation += 5556;
                }
        }
        presentation = 0;
        gtk_widget_destroy(window);
}

/* Pi leaves blank rows below its editor when slash completions close.
 * The first fields of /backend fill that space, then the page scrolls.
 * tmux can send the whole change as a repaint with no insert command. */
static void
framed_report(gconstpointer data)
{
        int growth = ABS(GPOINTER_TO_INT(data));
        gboolean sparse = GPOINTER_TO_INT(data) < 0;
        int history = 38 - growth;
        int shift = 11 - growth;
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, 20);
        GtkWidget* window = show(term);
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &pad);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term);
        int x = scale * (pad.left + vte_terminal_get_char_width(term));
        int top = scale * pad.top;
        cairo_surface_t* before = NULL;
        presentation = g_get_monotonic_time();
        for (int pass = 0; pass < 2; ++pass) {
                g_autoptr(GString) frame = g_string_new("\033[?25l\033[?2026h");
                if (pass && sparse)
                        g_string_append_printf(frame, "\033[%dS", shift);
                g_string_append(frame, "\033[H\033[J");
                for (int i = pass ? shift : 0; i < history; ++i) {
                        if (!sparse || i % 3 == 1)
                                g_string_append_printf(frame, "history %d", i);
                        g_string_append(frame, "\r\n");
                }
                if (pass) {
                        for (int i = 0; i < 11; ++i)
                                g_string_append_printf(frame, "\033[48;2;255;%d;0m    \033[0m field %d\r\n", i, i);
                }
                g_string_append_printf(frame, "\r\n--------------\r\n\r\n--------------\r\nusage\r\nmodel"
                                       "\033[?2026l\033[%d;1H", pass ? 41 : history + 3);
                vte_terminal_feed(term, frame->str, frame->len);
                pump(65000);
                if (!pass)
                        before = snapshot(widget);
        }
        int travel = 0, drop = 0;
        gboolean filling = FALSE, scrolling = FALSE;
        for (int tick = 0; tick < 180; ++tick) {
                cairo_surface_t* now = snapshot(widget);
                travel = displacement(before, now, top + shift * h, (history - shift) * h,
                                      travel, shift * h);
                g_assert_cmpint(travel, >=, 0);
                int footer = top + (history + 1) * h;
                while (drop <= growth * h && memcmp(scanline(before, footer), scanline(now, footer + drop),
                                                     5 * h * cairo_image_surface_get_stride(now)))
                        ++drop;
                g_assert_cmpint(drop, <=, growth * h);
                if (!tick)
                        g_assert_cmpint(drop + travel, ==, 0);
                if (travel)
                        g_assert_cmpint(drop, ==, growth * h);
                filling |= drop > 0 && drop < growth * h;
                scrolling |= travel > 0 && travel < shift * h;
                for (int y = 0; y < drop + travel; ++y) {
                        int row = top + history * h - travel + y;
                        guint32 pixel = ((const guint32*)scanline(now, row))[x];
                        g_assert_cmphex(pixel & 0xffffff, ==, 0xff0000 | ((y / h) << 8));
                }
                cairo_surface_destroy(now);
                if (travel == shift * h)
                        break;
                presentation += 8333;
        }
        g_assert_true(filling && scrolling);
        g_assert_cmpint(travel, ==, shift * h);
        cairo_surface_destroy(before);
        presentation = 0;
        gtk_widget_destroy(window);
}

/* A second result can arrive before the first has travelled even one row.
 * The unchanged stripe must cross each join without dropping any rows. */
static void
output_burst(gconstpointer data)
{
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, 20);
        GtkWidget* window = show(term);
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &pad);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term);
        int x = scale * (pad.left + 60 * vte_terminal_get_char_width(term));
        int first = 10, last = first * h;
        gint64 start = g_get_monotonic_time();
        for (int tick = -1; tick <= 240; ++tick) {
                presentation = start + tick * G_USEC_PER_SEC / 120;
                if (tick == -1 || tick == 0 || tick == 2 || tick == 4) {
                        if (tick >= 0)
                                first += tick == 4 ? GPOINTER_TO_INT(data) : 15;
                        g_autofree char* frame = viewer_frame(first, TRUE);
                        vte_terminal_feed(term, frame, -1);
                        pump(60000);
                }
                int pos = viewer_position(widget, h, x, pad.top * scale);
                g_assert_cmpint(pos, >=, last);
                g_assert_cmpint(pos - last, <, 3 * h);
                g_assert_cmpint(pos, <=, first * h);
                last = pos;
                if (tick > 4 && pos == first * h)
                        break;
        }
        g_assert_cmpint(last, ==, first * h);
        presentation = 0;
        gtk_widget_destroy(window);
}

#define FOOTER "\033[40;1HWorking\033[43;1H> prompt\033[44;1Hmodel usage\033[43;3H"
#define PANEL "\033[30;1HWorking\033[32;1HQueued inputs\033[34;1HChoose a schedule" \
              "\033[36;1H1. Daily\033[38;1H2. Weekly\033[40;1H3. Never\033[43;1HSubmit\033[44;1H"

enum Redraw { PANEL_PAIR, PANEL_ADJACENT, PREVIEW_PAIR, THREE_INSERT, THREE_SCROLL,
              REFLOW, REFLOW_SCROLL, REFLOW_INSERT,
              SAME_WRAP, PARKED_CURSOR, RETURN_CURSOR, STATUS_CURSOR, FOOTER_DETAIL,
              CLEAR_TAIL, CLEAR_PANEL, CLEAR_VISIBLE,
              INSERT_TAIL, INSERT_SCREEN };

static const int redraw_rows[] = {
        [PANEL_PAIR] = 3, [PANEL_ADJACENT] = 2, [PREVIEW_PAIR] = 4, [CLEAR_PANEL] = 3,
        [THREE_INSERT] = 9, [THREE_SCROLL] = 17,
        [REFLOW] = 3, [REFLOW_SCROLL] = 3, [REFLOW_INSERT] = 3, [SAME_WRAP] = 4,
        [PARKED_CURSOR] = 3, [RETURN_CURSOR] = 3, [STATUS_CURSOR] = 3, [FOOTER_DETAIL] = 3,
        [INSERT_SCREEN] = 0
};

static gboolean
has_panel(enum Redraw kind)
{
        return kind == PANEL_PAIR || kind == PANEL_ADJACENT || kind == CLEAR_PANEL;
}

static void
wrapped_command(GString* frame, enum Redraw kind, gboolean second)
{
        /* The shorter heading saves one continuation. The first line
         * of output now occupies the last row of the running command. */
        if (!second) {
                g_string_append(frame, kind == SAME_WRAP ?
                                "\033[36;1H• Running rg -n pattern src tests\r\n  │ README.md && git diff\r\n  │ --check" :
                                "\033[35;1H• Running rg -n pattern src\r\n  │ tests README.md\r\n  │ && git diff\r\n  │ --check");
                return;
        }
        g_string_append(frame, "\033[32;1H• Ran rg -n pattern src tests\r\n  │ README.md && git\r\n  │ diff --check");
        char const* lines[] = {" └ src/main.c:20", "   tests/main.c:13", "   README.md:42", "   +14 lines"};
        for (int i = 0; i < 4; ++i)
                g_string_append_printf(frame, "\r\n\033[48;2;255;0;0m \033[0m%s", lines[i]);
}

static void
redraw_frame(VteTerminal* term, enum Redraw kind, gboolean second)
{
        gboolean panel = has_panel(kind);
        gboolean wrapped = kind >= REFLOW && kind <= SAME_WRAP;
        gboolean growing = kind >= PARKED_CURSOR && kind <= FOOTER_DETAIL;
        int shift = second ? redraw_rows[kind] : 0;
        g_autoptr(GString) frame = g_string_new("\033[?2026h\033[?25l");
        if (second && (kind == INSERT_TAIL || kind == INSERT_SCREEN))
                g_string_append(frame, kind == INSERT_TAIL ? "\033[31;r\033[31;1H\033[3T\033[r" : "\033[3T");
        if (second && kind == REFLOW_SCROLL)
                g_string_append(frame, "\033[1;33r\033[3S\033[r");
        if (second && kind == THREE_SCROLL)
                g_string_append(frame, "\033[1;32r\033[17S\033[r");
        if (second && kind == REFLOW_INSERT)
                g_string_append(frame, "\033[33;r\033[33;1H\033[3T\033[r");
        g_string_append(frame, "\033[H\033[J");
        int history = panel ? 23 : kind == PREVIEW_PAIR ? 35 : 38;
        gboolean three = kind == THREE_INSERT || kind == THREE_SCROLL;
        if (three)
                history = 15 + redraw_rows[kind];
        if (wrapped)
                history = 30 + redraw_rows[kind];
        if (growing)
                history = 31;
        for (int r = 1; r <= history - shift; ++r)
                g_string_append_printf(frame, "\033[%d;1H%s %d", r, second && !shift ? "diff" : "history", r + shift);
        if (growing) {
                /* A five-row preview grows to eight rows. A history-only
                 * scroll leaves the last six rows at their final positions. */
                g_string_append(frame, second ? "\033[30;1H• Ran cd /demo" : "\033[33;1H• Running cd /demo");
                g_string_append(frame, "\r\n  │ find files\r\n  │ list names\r\n  │ … +1 line");
                g_string_append(frame, second ? "\r\n  └ first\r\n    second\r\n    third\r\n    +10 lines" :
                                                "\r\n  └ pending");
                g_string_append(frame, "\033[39;1HWorking\033[42;1H> prompt\033[43;1Hmodel usage");
                if (kind != FOOTER_DETAIL || second)
                        g_string_append(frame, "\033[44;1HGoal active");
                if (!second || kind == FOOTER_DETAIL)
                        g_string_append(frame, "\033[42;3H");
                else if (kind == STATUS_CURSOR)
                        g_string_append(frame, "\033[39;60H\033[?25h");
        } else if (three) {
                /* A background command completes between two results.
                 * Both lower headings have identical text. */
                g_string_append_printf(frame, "\033[%d;1H• Started cd /demo\r\n  │ set -eu\r\n  │ prepare"
                                       "\r\n  │ … +8 lines\r\n  └ ready", history - shift + 2);
                if (second)
                        g_string_append(frame, "\033[23;1H\033[48;2;255;0;0m•\033[0m Ran cd /demo\r\n  │ set -eu"
                                        "\r\n  │ check\r\n  │ … +27 lines\r\n  └ online\r\n    code 0"
                                        "\r\n    ready\r\n    +2 lines");
                if (second || kind == THREE_INSERT)
                        g_string_append(frame, "\033[32;1H• Ran cd /demo\r\n  │ report\r\n  │ details"
                                        "\r\n  └ 246\r\n    247\r\n    248\r\n    +247 lines");
        } else if (wrapped)
                wrapped_command(frame, kind, second);
        else if (kind == PREVIEW_PAIR) {
                g_string_append(frame, second ?
                        "\033[33;1H\033[48;2;255;0;0m \033[0m Explored\r\n  └ Search in README"
                        "\r\n\033[48;2;0;255;0m \033[0m Ran ps\r\n    │ head\r\n    └ PID\r\n      123" :
                        "\033[37;1H• Running ps\r\n    │ head");
        } else if (shift)
                g_string_append_printf(frame, "\033[%d;1H• Explored\r\n  └ Search in README", 25 - shift);
        if (panel)
                g_string_append(frame, "\033[25;1H• Ran ps\r\n    │ head\r\n    └ PID\r\n      123" PANEL);
        else if (!growing) {
                g_string_append(frame, FOOTER);
                if (kind != REFLOW_INSERT)
                        g_string_append(frame, "\033[?25h");
        }
        g_string_append(frame, "\033[?2026l");
        vte_terminal_feed(term, frame->str, frame->len);
}

static void
wait_for_cursor_row(VteTerminal* term, int row)
{
        glong x, y;
        gint64 deadline = g_get_monotonic_time() + G_USEC_PER_SEC;
        do {
                g_main_context_iteration(NULL, FALSE);
                vte_terminal_get_cursor_position(term, &x, &y);
        } while (y != row - 1 && g_get_monotonic_time() < deadline);
        g_assert_cmpint(y, ==, row - 1);
}

enum Preview { RESTORE_WRAP, REMOVE_WRAP, RESTORE_BOTTOM, REMOVE_BOTTOM, RESTORE_HEADING, EDIT_BOTTOM };

/* tmux may forward the removal, first line and continuation separately.
 * Exercise the same sequence before and after the footer reaches row 44. */
static void
wrapped_preview(gconstpointer data)
{
        enum Preview kind = GPOINTER_TO_INT(data);
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, 20);
        GtkWidget* window = show(term);
        gboolean restore = kind == RESTORE_WRAP || kind == RESTORE_BOTTOM || kind == RESTORE_HEADING;
        gboolean heading = kind == RESTORE_HEADING;
        int prompt = kind == RESTORE_WRAP || kind == REMOVE_WRAP ? 28 : 41;
        int prompts[] = {prompt - (heading ? 2 : 3), prompt - 1, prompt};
        g_autofree char* initial = g_strdup_printf("\033[%d;1Hhistory\033[%d;1H%s\r\nsecond line"
                        "\033[%d;1H> prompt\r\n\r\nstatus\r\ninterrupt\033[%d;3H",
                        prompt - 6, prompt - 4, heading ? "" : "first line", prompt, prompt);
        vte_terminal_feed(term, initial, -1);
        pump(80000);
        cairo_surface_t* before = snapshot(widget);
        int height = cairo_image_surface_get_height(before);
        for (int i = restore ? 0 : 1; i < (restore ? 3 : 2); ++i) {
                g_autoptr(GString) frame = g_string_new("\033[?2026h");
                if (i && restore) {
                        int row = prompts[i - 1] - 2;
                        g_string_append_printf(frame, "\033[%d;44r\033[%d;1H", row, row);
                        for (int j = prompts[i - 1]; j < prompts[i]; ++j)
                                g_string_append(frame, "\033M");
                        g_string_append(frame, "\033[r");
                }
                g_string_append_printf(frame, "\033[%d;1H\033[J", prompt - 5);
                if (i && !heading)
                        g_string_append_printf(frame, "\033[%d;1H%s", prompt - 4,
                                               kind == EDIT_BOTTOM ? "edited line" : "first line");
                if (i == 2)
                        g_string_append_printf(frame, "\033[%d;1Hsecond line", prompt - 3);
                g_string_append_printf(frame, "\033[%d;1H> prompt"
                        "\r\n\r\nstatus\r\ninterrupt\033[J\033[%d;3H\033[?2026l",
                        prompts[i], prompts[i]);
                vte_terminal_feed(term, frame->str, frame->len);
                wait_for_cursor_row(term, prompts[i]);
                cairo_surface_t* now = snapshot(widget);
                g_assert_cmpint(displacement(before, now, 0, height, 0, 0), ==, kind == EDIT_BOTTOM ? -1 : 0);
                cairo_surface_destroy(now);
        }
        pump(90000);
        cairo_surface_t* settled = snapshot(widget);
        g_assert_cmpint(displacement(before, settled, 0, height, 0, 0), ==, restore ? 0 : -1);
        cairo_surface_destroy(settled);
        cairo_surface_destroy(before);
        gtk_widget_destroy(window);
}

enum Split { AFTER_ERASE = 1, AFTER_RESERVE = 2, EXPIRE_HOLD = 4 };

/* tmux can send three synchronized updates for one command completion.
 * The visible cursor stays above the footer until the last update. */
static void
split_completion(gconstpointer data)
{
        int split = GPOINTER_TO_INT(data);
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, 20);
        vte_terminal_set_cursor_blink_mode(term, VTE_CURSOR_BLINK_OFF);
        GtkWidget* window = show(term);
        int h = gtk_widget_get_scale_factor(widget) * vte_terminal_get_char_height(term);
        char const* footer = "\033[39;1HWorking\033[42;1H> prompt\033[44;1Husage\033[?25h\033[42;3H";
        char const* erase = "\033[?2026h\033[30;1H\033[J\033[A\033[K\033[?2026l";
        char const* reserve = "\033[?2026h\033[29;44r\033[29;1H\033M\033M\033M\033M\033M"
                              "\033M\033M\033M\033M\033[r\033[37;1H\033[?2026l";
        g_autofree char* initial = g_strconcat("history\033[28;1Hprevious\033[30;1HRunning command"
                "\r\n  line 2\r\n  line 3\r\n  ...", footer, NULL);
        g_autofree char* final = g_strconcat("\033[?2026h\033[30;1HRan command"
                "\r\n  line 2\r\n  line 3\r\n  ...\r\n  output\r\n  output\r\n  output\r\n  +86 lines",
                footer, "\033[?2026l", NULL);
        vte_terminal_feed(term, initial, -1);
        pump(80000);
        presentation = g_get_monotonic_time();
        cairo_surface_t* before = snapshot(widget);
        int height = cairo_image_surface_get_height(before);
        for (int i = 0; i < 2; ++i) {
                vte_terminal_feed(term, i ? reserve : erase, -1);
                if (!(split & (i ? AFTER_RESERVE : AFTER_ERASE)))
                        continue;
                wait_for_cursor_row(term, i ? 37 : 29);
                cairo_surface_t* held = snapshot(widget);
                g_assert_cmpint(displacement(before, held, 0, height, 0, 0), ==, 0);
                cairo_surface_destroy(held);
                if (split & EXPIRE_HOLD) {
                        pump(90000);
                        cairo_surface_t* cleared = snapshot(widget);
                        g_assert_cmpint(displacement(before, cleared, height - 6 * h, 6 * h, 0, 0), ==, -1);
                        cairo_surface_destroy(cleared);
                }
        }
        vte_terminal_feed(term, final, -1);
        wait_for_cursor_row(term, 42);
        for (int tick = 0; tick <= 90; ++tick) {
                cairo_surface_t* now = snapshot(widget);
                g_assert_cmpint(displacement(before, now, height - 6 * h, 6 * h, 0, 0), ==, 0);
                if (tick == 90)
                        g_assert_cmpint(displacement(before, now, height - 15 * h, 8 * h, 0, 0), ==, -1);
                cairo_surface_destroy(now);
                presentation += 8333;
        }
        presentation = 0;
        cairo_surface_destroy(before);
        gtk_widget_destroy(window);
}

static void
redraw(gconstpointer data)
{
        enum Redraw kind = GPOINTER_TO_INT(data);
        VteTerminal* term = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* widget = GTK_WIDGET(term);
        vte_terminal_set_xfce_smooth_scroll_output(term, TRUE, 50, 70, 20);
        GtkWidget* window = show(term);
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(widget), GTK_STATE_FLAG_NORMAL, &pad);
        int scale = gtk_widget_get_scale_factor(widget);
        int h = scale * vte_terminal_get_char_height(term), top = scale * pad.top;
        gboolean growing = kind >= PARKED_CURSOR && kind <= FOOTER_DETAIL;
        int bottom = has_panel(kind) ? 29 : growing ? 38 : 39;
        int distance = redraw_rows[kind] * h;
        redraw_frame(term, kind, FALSE);
        pump(80000);
        presentation = g_get_monotonic_time();
        cairo_surface_t* before = snapshot(widget);
        if (kind == CLEAR_TAIL || kind == CLEAR_PANEL || kind == CLEAR_VISIBLE) {
                /* An erase can be delivered as a complete synchronized paint
                 * before the rest of the pane. A real erase must still win. */
                vte_terminal_feed(term, kind == CLEAR_VISIBLE ? "\033[24;1H\033[J\033[42;1H" :
                                  "\033[?2026h\033[?25l\033[24;1H\033[J\033[?2026l", -1);
                wait_for_cursor_row(term, kind == CLEAR_VISIBLE ? 42 : 24);
                cairo_surface_t* held = snapshot(widget);
                g_assert_cmpint(displacement(before, held, top, 44 * h, 0, 0), ==, 0);
                cairo_surface_destroy(held);
                if (kind == CLEAR_TAIL) {
                        pump(100000);
                        cairo_surface_t* cleared = snapshot(widget);
                        g_assert_cmpint(displacement(before, cleared, top + 39 * h, 5 * h, 0, 0), ==, -1);
                        cairo_surface_destroy(cleared);
                }
        }
        redraw_frame(term, kind, TRUE);
        pump(80000);
        int last = 0;
        int visible = 0;
        gboolean intermediate = FALSE;
        for (int tick = 0; tick <= 180; ++tick) {
                if (tick)
                        presentation += 8333;
                if (kind == RETURN_CURSOR && tick == 4) {
                        vte_terminal_feed(term, "\033[42;3H", -1);
                        pump(30000);
                }
                cairo_surface_t* now = snapshot(widget);
                /* The whole panel, including all separator rows, stays put. */
                int start = bottom * h + (kind == STATUS_CURSOR ? h + scale : 0);
                int end = kind == FOOTER_DETAIL ? 43 : 44;
                g_assert_cmpint(displacement(before, now, top + start, end * h - start, 0, 0), ==, 0);
                if (distance) {
                        gboolean three = kind == THREE_INSERT || kind == THREE_SCROLL;
                        int travel = displacement(before, now, top + distance, (three ? 15 : 18) * h, last, distance);
                        g_assert_cmpint(travel, >=, last);
                        int left = distance - travel;
                        if (growing) {
                                /* Both continuations and the truncation marker
                                 * must stay attached to history. */
                                int y = top + 33 * h;
                                g_assert_cmpint(displacement(before, now, y, 3 * h, travel, travel), ==, travel);
                                if (kind == STATUS_CURSOR) {
                                        /* The cursor outline can overlap the blank
                                         * separator. Never copy it into the result. */
                                        int x = scale * pad.left + 59 * scale * vte_terminal_get_char_width(term);
                                        for (; y < top + bottom * h - scale; ++y)
                                                g_assert_cmpint(memcmp(scanline(before, y) + 4 * x,
                                                                       scanline(now, y) + 4 * x, 4 * scale), ==, 0);
                                }
                                intermediate |= travel > 0 && left > 0;
                        } else if (three) {
                                int y = top + 16 * h;
                                g_assert_cmpint(memcmp(scanline(before, y + distance), scanline(now, y + left),
                                                       5 * h * cairo_image_surface_get_stride(now)), ==, 0);
                                if (travel > 0 && left <= 14 * h) {
                                        int x = scale * (pad.left + vte_terminal_get_char_width(term) / 2);
                                        guint32 marker = ((guint32 const*)scanline(now, y + left + 6 * h))[x];
                                        g_assert_cmpint((marker >> 16) & 255, >, (marker & 255) + 4);
                                        intermediate |= left > 0;
                                }
                        } else if (kind >= REFLOW && kind <= SAME_WRAP) {
                                if (kind == SAME_WRAP) {
                                        /* The continuation bar is unchanged. It must
                                         * stay opaque while the result enters. */
                                        int width = scale * (pad.left + 3 * vte_terminal_get_char_width(term));
                                        for (int y = top + 37 * h; y < top + 38 * h; ++y)
                                                g_assert_cmpint(memcmp(scanline(before, y), scanline(now, y - travel),
                                                                       width * sizeof(guint32)), ==, 0);
                                }
                                /* Sample the four moving rows, including the
                                 * gap above the fixed status. Each frame must
                                 * contain a growing prefix of the results. */
                                int count = 0;
                                for (int i = 0; i < 4; ++i) {
                                        int y = top + (34 + i) * h + left + h / 2;
                                        if (y >= top + bottom * h)
                                                break;
                                        guint32 pixel = ((guint32 const*)scanline(now, y))[scale * pad.left];
                                        if (((pixel >> 16) & 255) > (pixel & 255) + 4) {
                                                g_assert_cmpint(i, ==, count);
                                                ++count;
                                        }
                                }
                                g_assert_cmpint(count, >=, visible);
                                g_assert_cmpint(count, <=, visible + 1);
                                visible = count;
                                intermediate |= count == 1 && travel > 0 && travel < h;
                                if (!left)
                                        g_assert_cmpint(count, ==, 4);
                        } else if (kind == PREVIEW_PAIR) {
                                /* A result below the replacement must never
                                 * appear before the replacement heading. */
                                int x = scale * pad.left;
                                int y = top + 32 * h + left + h / 2;
                                guint32 upper = ((guint32 const*)scanline(now, y))[x];
                                guint32 lower = ((guint32 const*)scanline(now, y + 2 * h))[x];
                                if (((lower >> 8) & 255) > (lower & 255) + 3) {
                                        g_assert_cmpint((upper >> 16) & 255, >, (upper & 255) + 3);
                                        intermediate |= left > 0;
                                }
                        } else if (left > 0 && left < h) {
                                /* The second heading moves with history even
                                 * when its text did not change. */
                                int y = top + 24 * h;
                                g_assert_cmpint(memcmp(scanline(before, y), scanline(now, y + left),
                                                       h * cairo_image_surface_get_stride(now)), ==, 0);
                                intermediate = TRUE;
                        }
                        last = travel;
                } else if (tick == 2)
                        g_assert_cmpint(displacement(before, now, top, 18 * h, 0, 0), ==, -1);
                cairo_surface_destroy(now);
                if (tick > 1 && last == distance)
                        break;
        }
        g_assert_cmpint(last, ==, distance);
        if (distance)
                g_assert_true(intermediate);
        cairo_surface_destroy(before);
        presentation = 0;
        gtk_widget_destroy(window);
}

int
main(int argc, char** argv)
{
        g_test_init(&argc, &argv, NULL);
        if (!gtk_init_check(&argc, &argv))
                return 77;
        g_test_add_data_func("/motion/completion/erase", GINT_TO_POINTER(AFTER_ERASE), split_completion);
        g_test_add_data_func("/motion/completion/reserve", GINT_TO_POINTER(AFTER_RESERVE), split_completion);
        g_test_add_data_func("/motion/completion/both", GINT_TO_POINTER(AFTER_ERASE | AFTER_RESERVE), split_completion);
        g_test_add_data_func("/motion/completion/late-reserve", GINT_TO_POINTER(AFTER_ERASE | EXPIRE_HOLD), split_completion);
        g_test_add_data_func("/motion/completion/late-repaint", GINT_TO_POINTER(AFTER_RESERVE | EXPIRE_HOLD), split_completion);
        g_test_add_data_func("/motion/redraw/recommit-wrap", GINT_TO_POINTER(RESTORE_WRAP), wrapped_preview);
        g_test_add_data_func("/motion/redraw/remove-wrap", GINT_TO_POINTER(REMOVE_WRAP), wrapped_preview);
        g_test_add_data_func("/motion/redraw/recommit-bottom", GINT_TO_POINTER(RESTORE_BOTTOM), wrapped_preview);
        g_test_add_data_func("/motion/redraw/remove-bottom", GINT_TO_POINTER(REMOVE_BOTTOM), wrapped_preview);
        g_test_add_data_func("/motion/redraw/recommit-heading", GINT_TO_POINTER(RESTORE_HEADING), wrapped_preview);
        g_test_add_data_func("/motion/redraw/edit-bottom", GINT_TO_POINTER(EDIT_BOTTOM), wrapped_preview);
        g_test_add_data_func("/motion/redraw/panel-pair", GINT_TO_POINTER(PANEL_PAIR), redraw);
        g_test_add_data_func("/motion/redraw/panel-adjacent", GINT_TO_POINTER(PANEL_ADJACENT), redraw);
        g_test_add_data_func("/motion/redraw/preview-pair", GINT_TO_POINTER(PREVIEW_PAIR), redraw);
        g_test_add_data_func("/motion/redraw/three-insert", GINT_TO_POINTER(THREE_INSERT), redraw);
        g_test_add_data_func("/motion/redraw/three-scroll", GINT_TO_POINTER(THREE_SCROLL), redraw);
        g_test_add_data_func("/motion/redraw/reflow", GINT_TO_POINTER(REFLOW), redraw);
        g_test_add_data_func("/motion/redraw/reflow-scroll", GINT_TO_POINTER(REFLOW_SCROLL), redraw);
        g_test_add_data_func("/motion/redraw/reflow-insert", GINT_TO_POINTER(REFLOW_INSERT), redraw);
        g_test_add_data_func("/motion/redraw/same-wrap", GINT_TO_POINTER(SAME_WRAP), redraw);
        g_test_add_data_func("/motion/redraw/parked-cursor", GINT_TO_POINTER(PARKED_CURSOR), redraw);
        g_test_add_data_func("/motion/redraw/return-cursor", GINT_TO_POINTER(RETURN_CURSOR), redraw);
        g_test_add_data_func("/motion/redraw/status-cursor", GINT_TO_POINTER(STATUS_CURSOR), redraw);
        g_test_add_data_func("/motion/redraw/footer-detail", GINT_TO_POINTER(FOOTER_DETAIL), redraw);
        g_test_add_data_func("/motion/redraw/clear-visible", GINT_TO_POINTER(CLEAR_VISIBLE), redraw);
        g_test_add_data_func("/motion/redraw/clear-tail", GINT_TO_POINTER(CLEAR_TAIL), redraw);
        g_test_add_data_func("/motion/redraw/clear-panel", GINT_TO_POINTER(CLEAR_PANEL), redraw);
        g_test_add_data_func("/motion/redraw/insert-tail", GINT_TO_POINTER(INSERT_TAIL), redraw);
        g_test_add_data_func("/motion/redraw/insert-screen", GINT_TO_POINTER(INSERT_SCREEN), redraw);
        g_test_add_data_func("/motion/redraw/burst-tail", GINT_TO_POINTER(1), output_burst);
        g_test_add_data_func("/motion/redraw/burst-screen", GINT_TO_POINTER(15), output_burst);
        static const Replay cases[] = {
                {"pi.txt", 3, 33, 120, 50, 70, 20},
                {"codex.txt", 6, 31, 180, 50, 70, 20},
                {NULL, 8, 41, 60, 50, 70, 20},
                {NULL, 8, 41, 120, 50, 70, 20},
                {NULL, 8, 41, 180, 50, 70, 20},
                {NULL, 8, 41, 180, 20, 20, 1},
                {NULL, 8, 41, 60, 250, 400, 32},
        };
        for (guint i = 0; i < G_N_ELEMENTS(cases); ++i) {
                const Replay* c = &cases[i];
                g_autofree char* name = g_strdup_printf("/motion/%s/%dHz-lag%d",
                        c->file ? c->file : "pi-opsec-viewer", c->hz, c->lag);
                g_test_add_data_func(name, c, replay);
        }
        static const Stream one = {1, 1}, five = {5, 1}, pairs = {5, 2};
        g_test_add_data_func("/motion/stream/lag-one", &one, continuous);
        g_test_add_data_func("/motion/stream/lag-five", &five, continuous);
        g_test_add_data_func("/motion/stream/lag-pairs", &pairs, continuous);
        g_test_add_data_func("/motion/gesture/min", GINT_TO_POINTER(20), gesture);
        g_test_add_data_func("/motion/gesture/implicit-stop", GINT_TO_POINTER(200), gesture);
        g_test_add_data_func("/motion/gesture/max", GINT_TO_POINTER(300), gesture);
        static const Wheel wheels[] = {{.5, 2, 50}, {2.5, 2, 155}, {10., 1, 155}, {12., 1, 600}};
        for (guint i = 0; i < G_N_ELEMENTS(wheels); ++i) {
                g_autofree char* name = g_strdup_printf("/motion/wheel/%d-tenths", (int)(wheels[i].lines * 10));
                g_test_add_data_func(name, &wheels[i], wheel);
        }
        g_test_add_func("/motion/wheel/steady", steady_wheel);
        g_test_add_data_func("/motion/viewer-wheel/up", GINT_TO_POINTER(-1), viewer_scroll);
        g_test_add_data_func("/motion/viewer-wheel/down", GINT_TO_POINTER(1), viewer_scroll);
        g_test_add_data_func("/motion/viewer-wheel/grouped-down", GINT_TO_POINTER(1), viewer_grouped_scroll);
        g_test_add_data_func("/motion/viewer-wheel/grouped-up", GINT_TO_POINTER(-1), viewer_grouped_scroll);
        g_test_add_func("/motion/viewer-wheel/row-damage", viewer_row_damage);
        g_test_add_func("/motion/pty/between-frames", scroll_pty_input);
        g_test_add_data_func("/motion/margin/blank", NULL, viewer_margin);
        g_test_add_data_func("/motion/margin/outgoing", "colour", viewer_margin);
        g_test_add_data_func("/motion/viewer-wheel/from-output", GINT_TO_POINTER(1), viewer_transition);
        g_test_add_data_func("/motion/viewer-wheel/reverse-output", GINT_TO_POINTER(-1), viewer_transition);
        g_test_add_data_func("/motion/viewer-wheel/late-frame", NULL, viewer_transition);
        static const SplitWheel splits[] = {
                {"split-down", 1, SPLIT_PAIR}, {"split-up", -1, SPLIT_PAIR},
                {"blank-down", 1, SPLIT_BLANK}, {"blank-up", -1, SPLIT_BLANK},
                {"repeat-down", 1, SPLIT_REPEAT}, {"repeat-up", -1, SPLIT_REPEAT},
                {"status-down", 1, SPLIT_STATUS}, {"status-up", -1, SPLIT_STATUS},
                {"three-down", 1, SPLIT_THREE}, {"three-up", -1, SPLIT_THREE},
                {"prefix-down", 1, SPLIT_PREFIX}, {"prefix-up", -1, SPLIT_PREFIX},
                {"timeout-down", 1, SPLIT_TIMEOUT}, {"timeout-up", -1, SPLIT_TIMEOUT},
        };
        for (guint i = 0; i < G_N_ELEMENTS(splits); ++i) {
                g_autofree char* name = g_strdup_printf("/motion/viewer-wheel/%s", splits[i].name);
                g_test_add_data_func(name, &splits[i], viewer_split_wheel);
        }
        g_test_add_data_func("/motion/viewer-wheel/tmux-marker", "x$", viewer_marker);
        g_test_add_data_func("/motion/viewer-wheel/edited-last-cell", "xz", viewer_marker);
        g_test_add_data_func("/motion/viewer-wheel/edited-prefix", "z$", viewer_marker);
        g_test_add_data_func("/motion/report/short-menu", GINT_TO_POINTER(2), framed_report);
        g_test_add_data_func("/motion/report/full-menu", GINT_TO_POINTER(6), framed_report);
        g_test_add_data_func("/motion/report/sparse-scroll", GINT_TO_POINTER(-6), framed_report);
        g_test_add_data_func("/motion/picker/even", GINT_TO_POINTER(28), picker_navigation);
        g_test_add_data_func("/motion/picker/odd", GINT_TO_POINTER(29), picker_navigation);
        return g_test_run();
}
