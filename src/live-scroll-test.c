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

/* The application scrolls history and repaints the preview separately.
 * Mark the logical line that replaces the old preview in red. It must
 * travel with the green history marker right up to the fixed blue footer. */
enum FullScreenUpdate {
        WRAP, EDITED_WRAP, SHORT_TOOL, TWO_LINE_TOOL, SINGLE_RESULT, SHORT_RESULT,
        WRAPPED_TOOL, MIXED_TOOL, REPEATED,
        SYNCHRONIZED_TOOL
};

static gboolean
paired_tools(enum FullScreenUpdate update)
{
        return update == SHORT_TOOL || update == TWO_LINE_TOOL || update == SINGLE_RESULT ||
               update == SHORT_RESULT || update == WRAPPED_TOOL || update == MIXED_TOOL;
}

static void
full_screen_frame(VteTerminal* terminal, enum FullScreenUpdate update, int shift)
{
        g_autoptr(GString) frame = g_string_new("\033[?25l");
        gboolean const tool = paired_tools(update);
        gboolean const wrapped = update == SINGLE_RESULT || update == WRAPPED_TOOL || update == MIXED_TOOL;
        /* Vary the preview height independently of the inserted result. */
        int const preview_rows = update == SHORT_TOOL ? 1 : (wrapped || update == SHORT_RESULT ? 3 : 2);
        int const heading = 27 - preview_rows;
        if (shift && (update == WRAP || update == SHORT_TOOL || update == SHORT_RESULT))
                g_string_append_printf(frame, "\033[1;%dr\033[%dS\033[r", heading - 2, shift);
        for (int row = 1; row <= 26; ++row) {
                int const line = row + shift;
                g_string_append_printf(frame, "\033[%d;1H\033[2K", row);
                if (update == REPEATED && line <= 6) {
                        /* Two identical headings can mask a three-row
                         * shift. Track the second one by color alone. */
                        g_string_append(frame, line == 4 ? GREEN : "    ");
                        if (line % 3)
                                g_string_append(frame, line % 3 == 1 ? "• Ran" : "  │ command");
                        continue;
                }
                if (line == 14 && update != REPEATED)
                        g_string_append(frame, GREEN);
                if (line == heading || (tool && row == heading))
                        g_string_append(frame, RED);
                if (line < heading - 1 && !(line == heading - 2 && update == EDITED_WRAP))
                        g_string_append_printf(frame, "history %d", line);
                else if (line == heading && tool && shift)
                        g_string_append(frame, update == MIXED_TOOL ? "• Explored" : "• Ran first");
                else if (row == heading && tool)
                        g_string_append(frame, update == MIXED_TOOL && !shift ? "• Running first" : "• Running second");
                else if (row > heading && tool)
                        g_string_append(frame, wrapped ? "      │ continuation" : "      └ preview");
                else if (line > heading && tool && shift && row < heading - 1)
                        g_string_append_printf(frame, "      └ result %d", row);
                else if (!tool && line >= heading) {
                        if (update == EDITED_WRAP && !shift)
                                g_string_append_printf(frame, "partial %d", line);
                        else
                                g_string_append_printf(frame, "answer %d", line);
                }
        }
        if (tool)
                g_string_append(frame, "\033[27;1H\033[J\033[28;1H" BLUE "Working\033[31;1H> prompt");
        else
                g_string_append(frame, "\033[27;1H\033[J\033[29;1H" BLUE "> prompt");
        g_string_append(frame, "\033[32;1H");
        g_string_append(frame, "model usage\033[?25h");
        g_string_append(frame, tool ? "\033[31;4H" : "\033[29;8H");
        vte_terminal_feed(terminal, frame->str, frame->len);
}

static void
check_full_screen(gconstpointer data)
{
        gboolean const synchronized = GPOINTER_TO_INT(data) == SYNCHRONIZED_TOOL;
        enum FullScreenUpdate const update = synchronized ? MIXED_TOOL : GPOINTER_TO_INT(data);
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        int const height = cell_height_pixels(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        static int const displacements[] = {
                [WRAP] = 1, [EDITED_WRAP] = 1, [SHORT_TOOL] = 5, [TWO_LINE_TOOL] = 5,
                [SINGLE_RESULT] = 2, [SHORT_RESULT] = 3, [WRAPPED_TOOL] = 5, [MIXED_TOOL] = 3,
                [REPEATED] = 3,
        };
        int const rows = displacements[update];
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        gint64 resume = 0;
        int history = -1, preview = -1, footer = -1, distance = 0;
        gboolean intermediate = FALSE;
        full_screen_frame(terminal, update, 0);
        while (g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, x);
                int const green = marker_y(strip, 1);
                int const red = marker_y(strip, 0);
                int const blue = marker_y(strip, 2);
                if (history < 0) {
                        if (green < 0 || blue < 0 || red < 0)
                                continue;
                        history = green;
                        preview = red;
                        footer = blue;
                        if (synchronized) {
                                /* Deliver the new lower block ahead of its history.
                                 * Force paints well beyond the fallback split-write wait. */
                                vte_terminal_feed(terminal, "\033[?2026h\033[24;1H\033[2K• Running second", -1);
                                gtk_widget_queue_draw(GTK_WIDGET(terminal));
                                resume = g_get_monotonic_time() + 100 * G_TIME_SPAN_MILLISECOND;
                        } else {
                                full_screen_frame(terminal, update, rows);
                        }
                        continue;
                }
                g_assert_cmpint(blue, ==, footer);
                g_assert_cmpint(green, >=, 0);
                g_assert_cmpint(red - green, ==, preview - history);
                if (paired_tools(update)) {
                        /* The second heading must follow the first at a
                         * constant distance as it enters above the spinner. */
                        int pixels = 0;
                        for (int y = red; y < blue; ++y) {
                                const guchar* p = gdk_pixbuf_read_pixels(strip) + y * gdk_pixbuf_get_rowstride(strip);
                                if (p[0] && !p[1] && !p[2]) {
                                        if (pixels == height)
                                                g_assert_cmpint(y - red, ==, rows * height);
                                        ++pixels;
                                }
                        }
                        if (history - green == rows * height)
                                g_assert_cmpint(pixels, ==, 2 * height);
                }
                if (resume && g_get_monotonic_time() >= resume) {
                        full_screen_frame(terminal, update, rows);
                        if (synchronized)
                                vte_terminal_feed(terminal, "\033[?2026l", -1);
                        resume = 0;
                }
                g_assert_cmpint(history - green, >=, distance);
                distance = history - green;
                intermediate |= distance % height != 0;
                if (distance == rows * height)
                        break;
        }
        g_assert_cmpint(history, >=, 0);
        g_assert_cmpint(distance, ==, rows * height);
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
        g_test_add_data_func("/live-scroll/full/wrap", GINT_TO_POINTER(WRAP), check_full_screen);
        g_test_add_data_func("/live-scroll/full/edited-wrap", GINT_TO_POINTER(EDITED_WRAP), check_full_screen);
        g_test_add_data_func("/live-scroll/full/short-tool", GINT_TO_POINTER(SHORT_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/two-line-tool", GINT_TO_POINTER(TWO_LINE_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/single-result", GINT_TO_POINTER(SINGLE_RESULT), check_full_screen);
        g_test_add_data_func("/live-scroll/full/short-result", GINT_TO_POINTER(SHORT_RESULT), check_full_screen);
        g_test_add_data_func("/live-scroll/full/wrapped-tool", GINT_TO_POINTER(WRAPPED_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/mixed-tool", GINT_TO_POINTER(MIXED_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/repeated", GINT_TO_POINTER(REPEATED), check_full_screen);
        g_test_add_data_func("/live-scroll/sync/tool", GINT_TO_POINTER(SYNCHRONIZED_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/sync/no-animation", GINT_TO_POINTER(PLAIN), check_sync_output);
        g_test_add_data_func("/live-scroll/sync/timeout", GINT_TO_POINTER(TIMED_OUT), check_sync_output);
        g_test_add_data_func("/live-scroll/sync/reset", GINT_TO_POINTER(RESET), check_sync_output);
        g_test_add_data_func("/live-scroll/sync/screen-switch", GINT_TO_POINTER(SCREEN_SWITCH), check_sync_output);
        return g_test_run();
}
