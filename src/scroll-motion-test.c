/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <vte/vte.h>
#include <dlfcn.h>
#include <math.h>
#include <string.h>
#include <time.h>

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
        {
                g_autofree char* path = g_build_filename(g_getenv("SCROLL_FIXTURES"), spec->file, NULL);
                g_autofree char* contents = NULL;
                g_assert_true(g_file_get_contents(path, &contents, NULL, NULL));
                g_auto(GStrv) frames = g_strsplit(g_strchomp(contents), "\n---\n", -1);
                g_assert_cmpint(g_strv_length(frames), ==, 2);
                first = decode(frames[0]);
                second = decode(frames[1]);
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

int
main(int argc, char** argv)
{
        g_test_init(&argc, &argv, NULL);
        if (!gtk_init_check(&argc, &argv))
                return 77;
        static const Replay cases[] = {
                {"pi.txt", 3, 33, 120, 50, 70, 20},
                {"codex.txt", 6, 31, 180, 50, 70, 20},
        };
        for (guint i = 0; i < G_N_ELEMENTS(cases); ++i) {
                const Replay* c = &cases[i];
                g_autofree char* name = g_strdup_printf("/motion/%s/%dHz-lag%d",
                        c->file, c->hz, c->lag);
                g_test_add_data_func(name, c, replay);
        }
        return g_test_run();
}
