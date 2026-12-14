/* SPDX-License-Identifier: LGPL-3.0-or-later */

#include <vte/vte.h>

/* Mark the streamed answer and the prompt independently. The grid already
 * has the correct final text while the displayed pixels are still moving. */
#define RED "\033[48;2;255;0;0m    \033[0m"
#define BLUE "\033[48;2;0;0;255m    \033[0m"
#define GREEN "\033[48;2;0;255;0m    \033[0m"
#define ANSWER "\033[7;1H" RED "First line\r\nSecond line\r\nThird line"
#define PROMPT BLUE "> prompt\r\n\r\nmodel usage"
#define INSERT "\033[6;r\033[6;1H\033M\033M\033M\033M\033[r"

static int
marker_y(GdkPixbuf* strip, int channel)
{
        const guchar* pixel = gdk_pixbuf_read_pixels(strip);
        for (int y = 0; y < gdk_pixbuf_get_height(strip); ++y, pixel += gdk_pixbuf_get_rowstride(strip))
                if (pixel[channel] == 255 && pixel[(channel + 1) % 3] == 0 && pixel[(channel + 2) % 3] == 0)
                        return y;
        return -1;
}

static GtkWidget*
make_window(VteTerminal* terminal)
{
        GtkWidget* window = gtk_offscreen_window_new();
        gtk_container_add(GTK_CONTAINER(window), GTK_WIDGET(terminal));
        vte_terminal_set_size(terminal, 40, 32);
        GtkRequisition size;
        gtk_widget_show(GTK_WIDGET(terminal));
        gtk_widget_get_preferred_size(GTK_WIDGET(terminal), NULL, &size);
        gtk_widget_set_size_request(GTK_WIDGET(terminal), size.width, size.height);
        gtk_widget_show_all(window);
        return window;
}

static int
cell_height_pixels(VteTerminal* terminal)
{
        return gtk_widget_get_scale_factor(GTK_WIDGET(terminal)) * vte_terminal_get_char_height(terminal);
}

static GdkPixbuf*
pixel_strip(GtkWidget* window, int x)
{
        cairo_surface_t* surface = gtk_offscreen_window_get_surface(GTK_OFFSCREEN_WINDOW(window));
        int const scale = gtk_widget_get_scale_factor(window);
        int const height = gtk_widget_get_allocated_height(window) * scale;
        if (scale == 1)
                return gdk_pixbuf_get_from_surface(surface, x, 0, 1, height);

        /* Read the actual device pixels. GDK otherwise averages adjacent
         * rows at a moving edge when converting to logical coordinates. */
        cairo_surface_t* pixels = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, height);
        cairo_t* cr = cairo_create(pixels);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, surface, -x, 0);
        cairo_paint(cr);
        cairo_destroy(cr);
        GdkPixbuf* strip = gdk_pixbuf_get_from_surface(pixels, 0, 0, 1, height);
        cairo_surface_destroy(pixels);
        return strip;
}

static void
check_reverse_index(void)
{
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        int const height = cell_height_pixels(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        int const travel = 4 * height;
        int answer = -1, prompt = -1, distance = 0;
        gboolean sent = FALSE, intermediate = FALSE;
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        vte_terminal_feed(terminal, ANSWER "\033[12;1H" PROMPT "\r\ninterrupt\033[12;7H", -1);

        while (distance < travel && g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, x);
                int const red = marker_y(strip, 0);
                int const blue = marker_y(strip, 2);
                if (prompt < 0) {
                        if (red < 0 || blue < 0)
                                continue;
                        answer = red;
                        prompt = blue;
                }
                if (!sent) {
                        vte_terminal_feed(terminal, INSERT, -1);
                        sent = TRUE;
                        continue;
                }
                g_assert_cmpint(red, ==, answer + (blue - prompt));
                g_assert_cmpint(blue - prompt, >=, distance);
                g_assert_cmpint(blue - prompt, <=, travel);
                distance = blue - prompt;
                intermediate |= distance % height != 0;
        }
        g_assert_cmpint(distance, ==, travel);
        g_assert_true(intermediate);
        gtk_widget_destroy(window);
}

/* The Xfce extension is exported outside the public VTE headers. */
void vte_terminal_set_xfce_smooth_scroll_output(VteTerminal*, gboolean, guint, guint, guint);

enum SyncCase { PLAIN, TIMED_OUT, RESET, SCREEN_SWITCH };

static void
check_sync_output(gconstpointer data)
{
        enum SyncCase const test = GPOINTER_TO_INT(data);
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        if (test == PLAIN)
                vte_terminal_set_xfce_smooth_scroll_output(terminal, FALSE, 70, 70, 8);
        GtkWidget* window = make_window(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        gint64 const deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
        gint64 started = 0;
        gboolean released = FALSE, finished = FALSE;
        vte_terminal_feed(terminal, "\033[4;1H" RED, -1);
        while (g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, x);
                int const red = marker_y(strip, 0);
                int const green = marker_y(strip, 1);
                if (!started) {
                        if (red < 0)
                                continue;
                        started = g_get_monotonic_time();
                        vte_terminal_feed(terminal, "\033[?2026h", -1);
                        if (test == SCREEN_SWITCH)
                                vte_terminal_feed(terminal, "\033[?1049h", -1);
                        vte_terminal_feed(terminal, "\033[4;1H" GREEN, -1);
                        continue;
                }
                gint64 const elapsed = (g_get_monotonic_time() - started) / G_TIME_SPAN_MILLISECOND;
                if (green >= 0) {
                        g_assert_true(released);
                        g_assert_cmpint(red, ==, -1);
                        if (test == TIMED_OUT) {
                                g_assert_cmpint(elapsed, >=, 230);
                                g_assert_cmpint(elapsed, <, 385);
                        }
                        finished = TRUE;
                        break;
                }
                if (!released)
                        g_assert_cmpint(red, >=, 0);
                if (!released && elapsed >= 150) {
                        released = TRUE;
                        if (test == TIMED_OUT) {
                                /* Repeating SET must not restart the deadline. */
                                vte_terminal_feed(terminal, "\033[?2026h", -1);
                        } else if (test == RESET) {
                                vte_terminal_reset(terminal, TRUE, TRUE);
                                vte_terminal_feed(terminal, "\033[4;1H" GREEN, -1);
                        } else {
                                vte_terminal_feed(terminal, "\033[?2026l", -1);
                        }
                }
                gtk_widget_queue_draw(GTK_WIDGET(terminal));
        }
        g_assert_true(finished);
        gtk_widget_destroy(window);
}

int
main(int argc, char** argv)
{
        g_test_init(&argc, &argv, NULL);
        if (!gtk_init_check(&argc, &argv))
                return 77;
        g_test_add_func("/live-scroll/reverse-index", check_reverse_index);
        g_test_add_data_func("/live-scroll/sync/no-animation", GINT_TO_POINTER(PLAIN), check_sync_output);
        g_test_add_data_func("/live-scroll/sync/timeout", GINT_TO_POINTER(TIMED_OUT), check_sync_output);
        g_test_add_data_func("/live-scroll/sync/reset", GINT_TO_POINTER(RESET), check_sync_output);
        g_test_add_data_func("/live-scroll/sync/screen-switch", GINT_TO_POINTER(SCREEN_SWITCH), check_sync_output);
        return g_test_run();
}
