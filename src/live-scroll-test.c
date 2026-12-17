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

static void
check_logical_copy(void)
{
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        vte_terminal_feed(terminal,
                          "\xe2\x80\xa2 Hello\033]6973;1;4;2\033\\\r\n"
                          "  world (/home/\033]6973;1;6;2\033\\\r\n"
                          "  archive.sqlite3)\033]6973;1;1;2\033\\\r\n\r\n"
                          "  code\033]6973;1;4;2\033\\\r\n"
                          "no gutter\033]6973;1;2;2\033\\\r\n"
                          "  real indent\033]6973;1;2;66\033\\\r\n"
                          "  standalone\033]6973;1;2;2\033\\\r\n", -1);
        // Send the marked rows into scrollback, not just the visible grid.
        for (int i = 0; i < 100; i++)
                vte_terminal_feed(terminal, "filler\r\n", -1);
        gint64 const deadline = g_get_monotonic_time() + G_USEC_PER_SEC;
        while (g_get_monotonic_time() < deadline) {
                g_main_context_iteration(NULL, FALSE);
                glong row;
                vte_terminal_get_cursor_position(terminal, NULL, &row);
                if (row >= 108)
                        break;
                g_usleep(1000);
        }
        vte_terminal_select_all(terminal);
        char* text = vte_terminal_get_text_selected(terminal, VTE_FORMAT_TEXT);
        g_assert_true(g_str_has_prefix(text,
            "Hello world (/home/archive.sqlite3)\n\ncode\nno gutter\n  real indent\nstandalone\nfiller"));
        g_free(text);
        char* html = vte_terminal_get_text_selected(terminal, VTE_FORMAT_HTML);
        g_assert_nonnull(strstr(html, "archive.sqlite3"));
        g_free(html);
        vte_terminal_unselect_all(terminal);
        vte_terminal_set_size(terminal, 12, 32);
        vte_terminal_select_all(terminal);
        text = vte_terminal_get_text_selected(terminal, VTE_FORMAT_TEXT);
        g_assert_true(g_str_has_prefix(text, "Hello world (/home/archive.sqlite3)\n\ncode\n"));
        g_free(text);
        gtk_widget_destroy(window);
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
check_insert(gconstpointer data)
{
        gboolean commit = GPOINTER_TO_INT(data) != 0;
        gboolean synchronized = GPOINTER_TO_INT(data) == 4;
        gboolean split = GPOINTER_TO_INT(data) == 2 || synchronized;
        gboolean paragraph = GPOINTER_TO_INT(data) == 3;
        gint64 resume = 0;
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        int const height = cell_height_pixels(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        int const travel = (commit ? 2 : 4) * height;
        int answer = -1, prompt = -1, distance = 0;
        gboolean sent = FALSE, intermediate = FALSE;
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        vte_terminal_feed(terminal, paragraph ?
                          "\033[6;1Hmessage\033[9;1H" RED "Paragraph\033[12;1H" PROMPT "\033[12;7H" :
                          ANSWER "\033[12;1H" PROMPT "\r\ninterrupt\033[12;7H", -1);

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
                        if (split) {
                                /* Codex can clear the preview a paint before
                                 * writing the exact same text to history. */
                                if (synchronized)
                                        vte_terminal_feed(terminal, "\033[?2026h", -1);
                                vte_terminal_feed(terminal, "\033[6;1H\033[J\033[8;1H" PROMPT
                                                  "\r\ninterrupt\033[8;7H", -1);
                                if (synchronized)
                                        vte_terminal_feed(terminal, "\033[?2026l", -1);
                                resume = g_get_monotonic_time() + 25 * G_TIME_SPAN_MILLISECOND;
                                continue;
                        }
                }
                if (resume) {
                        g_assert_cmpint(red, ==, answer);
                        g_assert_cmpint(blue, ==, prompt);
                        if (g_get_monotonic_time() < resume)
                                continue;
                        resume = 0;
                }
                if (!sent) {
                        if (paragraph) {
                                /* The last line was visible before the activity
                                 * indicator arrived. It must stay visible. */
                                vte_terminal_feed(terminal, "\033[?2026h\033[8;r\033[8;1H\033[2T\033[r"
                                                  "\033[8;1H\033[J\033[9;1H" RED "Paragraph\033[11;1HWorking"
                                                  "\033[14;1H" PROMPT "\033[14;7H\033[?2026l", -1);
                                sent = TRUE;
                                continue;
                        }
                        /* Reserve four rows, rewrite the preview in place,
                         * remove the shortcut and move the prompt by two. */
                        if (synchronized)
                                vte_terminal_feed(terminal, "\033[?2026h", -1);
                        vte_terminal_feed(terminal, commit ?
                                          INSERT "\033[6;1H\033[J" ANSWER "\033[11;1HWorking"
                                          "\033[14;1H" PROMPT "\033[14;7H" : INSERT, -1);
                        if (synchronized)
                                vte_terminal_feed(terminal, "\033[?2026l", -1);
                        sent = TRUE;
                        continue;
                }
                g_assert_cmpint(red, ==, answer + (commit ? 0 : blue - prompt));
                g_assert_cmpint(blue - prompt, >=, distance);
                g_assert_cmpint(blue - prompt, <=, travel);
                distance = blue - prompt;
                intermediate |= distance % height != 0;
        }
        g_assert_cmpint(distance, ==, travel);
        g_assert_true(intermediate);
        gtk_widget_destroy(window);
}

/* The command heading must appear before its output. Every pixel already
 * exposed above the moving prompt must be at its final grid position, even
 * when a second batch arrives before the first one finishes. */
static void
check_insert_reveal(gconstpointer data)
{
        int const batches = GPOINTER_TO_INT(data);
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        int const height = cell_height_pixels(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        int const travel = batches * 4 * height;
        int header = -1, prompt = -1, distance = 0;
        gboolean intermediate = FALSE, appended = FALSE;
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        vte_terminal_feed(terminal, "\033[5;1H" GREEN "message\r\n" BLUE "Working"
                          "\r\n> prompt\r\nmodel usage\033[7;4H", -1);

        while (distance < travel && g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, x);
                int const green = marker_y(strip, 1);
                int const blue = marker_y(strip, 2);
                if (prompt < 0) {
                        if (green < 0 || blue < 0)
                                continue;
                        header = green;
                        prompt = blue;
                        vte_terminal_feed(terminal, INSERT "\033[6;1H" RED "Ran\r\n" GREEN "line 1\r\n"
                                          RED "line 2\r\n" GREEN "more lines\033[11;4H", -1);
                        continue;
                }
                g_assert_cmpint(green, ==, header);
                g_assert_cmpint(blue - prompt, >=, distance);
                g_assert_cmpint(blue - prompt, <=, travel);
                distance = blue - prompt;
                intermediate |= distance % height != 0;
                for (int y = prompt; y < blue; ++y) {
                        const guchar* p = gdk_pixbuf_read_pixels(strip) + y * gdk_pixbuf_get_rowstride(strip);
                        g_assert_cmpint(p[((y - prompt) / height) % 2], ==, 255);
                }
                if (batches == 2 && !appended && distance >= height) {
                        g_assert_cmpint(distance, <, 4 * height);
                        vte_terminal_feed(terminal, "\033[10;r\033[10;1H\033M\033M\033M\033M\033[r"
                                          "\033[10;1H" RED "Ran again\r\n" GREEN "line 3\r\n"
                                          RED "line 4\r\n" GREEN "done\033[15;4H", -1);
                        appended = TRUE;
                }
        }
        g_assert_cmpint(distance, ==, travel);
        g_assert_true(intermediate);
        gtk_widget_destroy(window);
}

/* A result can replace a two-line preview and move the next tool and
 * prompt down six rows in one redraw. Only the activity and prompt move.
 * Both tools must be uncovered at their final positions, in reading order. */
static void
check_insert_tools(gconstpointer data)
{
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        int const height = cell_height_pixels(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        int start = -1, distance = 0, visible = 0;
        gboolean intermediate = FALSE;
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        vte_terminal_feed(terminal, "\033[10;1Hmessage\033[12;1HStarted\033[14;1HExploring\r\nRead file"
                          "\033[17;1H" BLUE "Working\033[20;1H> prompt\r\n\r\nmodel usage\033[20;4H", -1);

        while (distance < 6 * height && g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, x);
                int const blue = marker_y(strip, 2);
                if (start < 0) {
                        if (blue < 0)
                                continue;
                        start = blue;
                        g_autofree char* update = g_strconcat(
                                "\033[?2026h", (char const*)data, "\033[13;1H\033[J\033[14;1H"
                                RED "Ran\r\n" RED "source\r\n" RED "return\r\n" RED "import\r\n" RED "more"
                                "\033[20;1H" GREEN "Explored\r\n" GREEN "Read file"
                                "\033[23;1H" BLUE "Working 2s\033[26;1H> prompt\r\n\r\nmodel usage"
                                "\033[26;4H\033[?2026l", NULL);
                        vte_terminal_feed(terminal, update, -1);
                        continue;
                }
                g_assert_cmpint(blue - start, >=, distance);
                g_assert_cmpint(blue - start, <=, 6 * height);
                distance = blue - start;
                int const top = start - 3 * height;
                int const red = marker_y(strip, 0);
                int const green = marker_y(strip, 1);
                if (red >= 0)
                        g_assert_cmpint(red, ==, top);
                if (green >= 0)
                        g_assert_cmpint(green, ==, top + 6 * height);
                int count = 0;
                for (int y = 0; y < 8 * height; ++y) {
                        if (y >= 5 * height && y < 6 * height)
                                continue;
                        const guchar* p = gdk_pixbuf_read_pixels(strip) + (top + y) * gdk_pixbuf_get_rowstride(strip);
                        if (p[y >= 6 * height] == 255 && p[2] == 0) {
                                g_assert_cmpint(count, ==, y < 5 * height ? y : y - height);
                                ++count;
                        }
                }
                g_assert_cmpint(count, >=, visible);
                visible = count;
                intermediate |= count > 0 && count < 2 * height;
        }
        g_assert_cmpint(distance, ==, 6 * height);
        g_assert_cmpint(visible, ==, 7 * height);
        g_assert_true(intermediate);
        gtk_widget_destroy(window);
}

/* A fourteen-line result fits two rows below the old transcript, then
 * scrolls twelve rows off the top. Its last line must enter with the diff. */
static void
check_first_overflow(gconstpointer data)
{
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        int const height = cell_height_pixels(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        g_autoptr(GString) frame = g_string_new(NULL);
        for (int i = 1; i < 23; ++i)
                g_string_append_printf(frame, "history %d\r\n", i);
        g_string_append(frame, RED "answer\033[25;1H" GREEN "Working\033[28;1H> prompt\r\n\r\nmodel usage");
        vte_terminal_feed(terminal, frame->str, frame->len);

        int start = -1, prompt = -1, distance = 0, growth = 0;
        gboolean intermediate = FALSE, expanding = FALSE;
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        while (distance < 12 * height && g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, x);
                int const red = marker_y(strip, 0);
                int const green = marker_y(strip, 1);
                int const blue = marker_y(strip, 2);
                if (start < 0) {
                        if (red < 0 || green < 0)
                                continue;
                        start = red;
                        prompt = green;
                        g_string_assign(frame, "\033[24;r\033[24;1H\033M\033M\033[r");
                        if (GPOINTER_TO_INT(data)) {
                                g_string_append(frame, "\033[1;25r\033[12S\033[r");
                        } else {
                                /* tmux forwards the insertion, then repaints
                                 * history without a separate scroll command. */
                                for (int row = 1; row <= 10; ++row)
                                        g_string_append_printf(frame, "\033[%d;1H\033[Khistory %d", row, row + 12);
                                g_string_append(frame, "\033[11;1H\033[K" RED "answer");
                        }
                        for (int row = 12; row < 25; ++row)
                                g_string_append_printf(frame, "\033[%d;1H\033[Kdiff %d", row, row);
                        g_string_append(frame, "\033[25;1H" BLUE "last change\033[30;7H");
                        vte_terminal_feed(terminal, frame->str, frame->len);
                        continue;
                }
                g_assert_cmpint(red, >=, 0);
                g_assert_cmpint(start - red, >=, distance);
                distance = start - red;
                g_assert_cmpint(green - prompt, >=, growth);
                growth = green - prompt;
                g_assert_cmpint(growth, <=, 2 * height);
                expanding |= growth > 0 && growth < 2 * height;
                if (distance)
                        g_assert_cmpint(growth, ==, 2 * height);
                intermediate |= distance % height != 0;
                if (blue >= 0 || distance == 12 * height)
                        g_assert_cmpint(blue - red, ==, 14 * height);
        }
        g_assert_cmpint(distance, ==, 12 * height);
        g_assert_true(expanding);
        g_assert_true(intermediate);
        gtk_widget_destroy(window);
}

/* More output can arrive during the reveal, first switching the direction
 * of the scroll command and then extending the pending upward scroll. */
static void
check_insert_overflow(void)
{
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        int const height = cell_height_pixels(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        int start = -1, prompt = -1, growth = 0, distance = 0, sent = 0;
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        vte_terminal_feed(terminal, "\033[13;1H" RED "answer\r\n" GREEN "Working"
                          "\033[22;1H> prompt\r\n\r\nmodel usage", -1);
        while (distance < 4 * height && g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, x);
                int const red = marker_y(strip, 0);
                int const green = marker_y(strip, 1);
                if (start < 0) {
                        if (red < 0 || green < 0)
                                continue;
                        start = red;
                        prompt = green;
                        vte_terminal_feed(terminal, "\033[14;r\033[14;1H\033[8L\033[r"
                                          "\033[14;1Hone\r\ntwo\r\nthree\r\nfour\r\nfive\r\nsix\r\nseven\r\neight", -1);
                        continue;
                }
                g_assert_cmpint(red, >=, 0);
                g_assert_cmpint(green - prompt, >=, growth);
                g_assert_cmpint(start - red, >=, distance);
                growth = green - prompt;
                distance = start - red;
                g_assert_cmpint(growth, <=, 8 * height);
                if (distance)
                        g_assert_cmpint(growth, ==, 8 * height);
                if (sent < 2 && growth >= (sent + 1) * height) {
                        g_assert_cmpint(growth, <, 8 * height);
                        vte_terminal_feed(terminal, "\033[1;21r\033[2S\033[r\033[20;1Hnext\r\nmore", -1);
                        ++sent;
                }
        }
        g_assert_cmpint(sent, ==, 2);
        g_assert_cmpint(distance, ==, 4 * height);
        gtk_widget_destroy(window);
}

/* Pi redraws its transcript above two blank rows, a spinner and a fixed
 * composer. Direct output includes a line feed, tmux can repaint instead. */
static void
stream_frame(VteTerminal* terminal, int count, gboolean direct)
{
        g_autoptr(GString) frame = g_string_new("\033[?25l");
        if (direct) {
                g_string_append(frame, "\033[999;1H");
                for (int i = 0; i < count; ++i)
                        g_string_append(frame, "\r\n");
        }
        for (int row = 1; row <= 24; ++row) {
                int const line = row + count;
                g_string_append_printf(frame, "\033[%d;1H\033[2K", row);
                if (count == 2 && row == 23)
                        continue; /* Paragraph break before the new text. */
                if (line == 16)
                        g_string_append(frame, GREEN);
                if (count && row == 24)
                        g_string_append(frame, RED);
                g_string_append_printf(frame, "line %d", line);
        }
        g_string_append_printf(frame, "\033[25;1H\033[J\033[48;2;0;0;0m    \033[0m"
                               "\033[27;1H" BLUE "Working %d\r\n--------\r\n> prompt\r\n--------", count);
        vte_terminal_feed(terminal, frame->str, frame->len);
}

static void
check_stream(gconstpointer data)
{
        int const count = GPOINTER_TO_INT(data);
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        int const height = cell_height_pixels(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        int start = -1, footer = -1, travelled = 0;
        gboolean early = FALSE, faded = FALSE;
        stream_frame(terminal, 0, FALSE);
        while (travelled < ABS(count) * height && g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, x);
                int const green = marker_y(strip, 1);
                int const blue = marker_y(strip, 2);
                if (start < 0) {
                        if (green < 0 || blue < 0)
                                continue;
                        start = green;
                        footer = blue;
                        stream_frame(terminal, ABS(count), count > 0);
                        continue;
                }
                g_assert_cmpint(blue, ==, footer);
                g_assert_cmpint(green, >=, 0);
                g_assert_cmpint(start - green, >=, travelled);
                travelled = start - green;
                /* The incoming red row can be transparent or faded, but it
                 * must never be sliced, detached or painted over the footer. */
                int red = -1, pixels = 0;
                for (int y = 0; y < footer; ++y) {
                        const guchar* p = gdk_pixbuf_read_pixels(strip) + y * gdk_pixbuf_get_rowstride(strip);
                        if (p[0] > 0 && !p[1] && !p[2]) {
                                if (red < 0)
                                        red = y;
                                ++pixels;
                                faded |= p[0] < 255;
                        }
                }
                if (pixels || travelled == ABS(count) * height) {
                        g_assert_cmpint(pixels, ==, height);
                        g_assert_cmpint(red - green, ==, (8 + ABS(count)) * height);
                        early |= red > footer - 3 * height;
                }
        }
        g_assert_cmpint(travelled, ==, ABS(count) * height);
        g_assert_true(early);
        if (ABS(count) <= 2)
                g_assert_true(faded);
        gtk_widget_destroy(window);
}

/* When the status line moves up mid-scroll it owns the gap immediately.
 * It must not travel with the transcript or be covered by its last line. */
static void
check_moving_footer(void)
{
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        GtkWidget* window = make_window(terminal);
        int const height = cell_height_pixels(terminal);
        int const x = 2 * vte_terminal_get_char_width(terminal);
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        int start = -1, footer = -1, travelled = 0;
        gboolean moved = FALSE, repainted = FALSE;
        stream_frame(terminal, 0, FALSE);
        while (travelled < 2 * height && g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, x);
                int const green = marker_y(strip, 1);
                int const blue = marker_y(strip, 2);
                if (start < 0) {
                        if (green < 0 || blue < 0)
                                continue;
                        start = green;
                        footer = blue;
                        stream_frame(terminal, 2, TRUE);
                        continue;
                }
                g_assert_cmpint(green, >=, 0);
                g_assert_cmpint(start - green, >=, travelled);
                travelled = start - green;
                if (!moved && marker_y(strip, 0) > footer - 2 * height) {
                        vte_terminal_feed(terminal, "\033[25;1H" BLUE "Working\033[27;1H\033[2K", -1);
                        moved = TRUE;
                }
                if (repainted || blue != footer) {
                        g_assert_true(moved);
                        g_assert_cmpint(blue, ==, footer - 2 * height);
                        if (!repainted)
                                g_assert_cmpint(travelled, <, 2 * height);
                        repainted = TRUE;
                }
        }
        g_assert_true(repainted);
        g_assert_cmpint(travelled, ==, 2 * height);
        gtk_widget_destroy(window);
}

/* The application scrolls history and repaints the preview separately.
 * Mark the logical line that replaces the old preview in red. It must
 * travel with the green history marker right up to the fixed blue footer. */
enum FullScreenUpdate {
        WRAP, EDITED_WRAP, SHORT_TOOL, TWO_LINE_TOOL, SINGLE_RESULT, SHORT_RESULT,
        WRAPPED_TOOL, MIXED_TOOL, REPEATED_TOOL, SPLIT_ANSWER, REWRITE, REPEATED, MERGED,
        MULTI_RESULT, MULTI_INSERT, MULTI_APPEND, PARTIAL_HISTORY, STATUS_DETAIL, STATUS_REPAINT,
        STATUS_EXPAND, SYNCHRONIZED_TOOL, PREFILL_BATCH, SPARSE_RESULTS, WRAPPED_ACTIVITY
};

static gboolean
paired_tools(enum FullScreenUpdate update)
{
        return update == SHORT_TOOL || update == TWO_LINE_TOOL || update == SINGLE_RESULT ||
               update == SHORT_RESULT || update == WRAPPED_TOOL || update == MIXED_TOOL ||
               update == REPEATED_TOOL;
}

static void
multi_result_frame(GString* frame, enum FullScreenUpdate update, int shift)
{
        /* A second result replaces the preview with two commands and
         * plain output in one redraw. A multiplexer can also include a
         * reverse index for the live area before repainting the history. */
        if (shift && update == MULTI_INSERT)
                g_string_append(frame, "\033[17;r\033[17;1H\033[9T\033[r");
        /* A scroll command only describes the committed history. Repainting
         * the rest of the screen can move the transcript by a different
         * amount, including when a status detail sits above the prompt. */
        if (shift && (update == PARTIAL_HISTORY || update == STATUS_EXPAND))
                g_string_append(frame, "\033[1;17r\033[3S\033[r");
        if (shift && (update == STATUS_DETAIL || update == STATUS_REPAINT))
                g_string_append(frame, "\033[1;17r\033[9S\033[r");
        for (int row = 1; row <= 26; ++row) {
                int const line = row + shift;
                g_string_append_printf(frame, "\033[%d;1H\033[2K", row);
                if (line == 14)
                        g_string_append(frame, GREEN);
                if (line == 19 || ((update == PARTIAL_HISTORY || update == STATUS_EXPAND) && row == 19))
                        g_string_append(frame, RED);
                if (update == STATUS_EXPAND && shift && row == 1)
                        g_string_append(frame, "edited first line");
                else if (line < 18)
                        g_string_append_printf(frame, "history %d", line);
                else if (line == 19)
                        g_string_append(frame, shift ? "• Ran first" : "• Running second");
                else if (line > 19 && line <= 26)
                        g_string_append_printf(frame, "      │ %s %d", shift ? "result" : "preview", line);
                else if (line == 28)
                        g_string_append(frame, "    • Ran second");
                else if (line > 28 && line < 33)
                        g_string_append_printf(frame, "      │ result %d", line);
                else if (line > 33)
                        g_string_append_printf(frame, "    output %d", line);
                /* The old preview and its replacement occupy the same
                 * moving rows. Track their colours away from the text. */
                if (line == 19 || line == 26)
                        g_string_append(frame, shift ? "\033[30G" GREEN : "\033[30G" RED);
        }
        if (update == STATUS_DETAIL || (update == STATUS_EXPAND && shift))
                g_string_append(frame, "\033[26;1H\033[J\033[27;1H" BLUE "Waiting\r\n  └ ");
        else
                g_string_append(frame, "\033[27;1H\033[J\033[28;1H" BLUE);
        g_string_append(frame, shift ? "Working now" : "Working");
        g_string_append(frame, "\033[31;1H> prompt");
        if (shift && update == STATUS_EXPAND)
                g_string_append(frame, " edited");
        g_string_append(frame, "\033[32;1Hmodel usage");
        if (shift && update == STATUS_REPAINT)
                g_string_append(frame, " changed");
        g_string_append(frame, "\033[?25h\033[31;4H");
}

/* Pi in tmux repaints the whole pane. Two rules surround the input row.
 * The activity label above it can wrap, while the prompt stays put. */
static void
framed_prompt_frame(GString* frame, enum FullScreenUpdate update, int shift)
{
        gboolean const wrapped = update == WRAPPED_ACTIVITY && shift;
        for (int row = 1; row <= 23 - wrapped; row++) {
                int const line = row + shift;
                g_string_append_printf(frame, "\033[%d;1H\033[2K", row);
                if (line == 11)
                        g_string_append(frame, GREEN);
                if (line == 23)
                        g_string_append(frame, RED);
                if (update == PREFILL_BATCH) {
                        /* The first reasoning line arrives in the same redraw
                         * that amends the earlier result and the batch total. */
                        if (line == 6 || line == 21)
                                g_string_append_printf(frame, "Tool Result %dms%s", line, shift ? "  1895 tok" : "");
                        else if (line == 23)
                                g_string_append(frame, shift ? "Tool Batch 5496 tok in 697ms" : "Tool Batch");
                        else if (line < 20)
                                g_string_append_printf(frame, "output %d", line);
                        else if (row == 23)
                                g_string_append(frame, "Next paragraph");
                } else if (line % 3 == 2 || row == 23) {
                        g_string_append_printf(frame, "short result %d", line);
                }
        }
        g_string_append_printf(frame, "\033[%d;1H\033[J", 24 - wrapped);
        if (wrapped)
                g_string_append(frame, "\033[25;1HGenerating");
        g_string_append(frame, "\033[26;1HWorking\033[28;1H" BLUE "--------------"
                               "\033[30;1H" BLUE "--------------\033[31;1Hmodel usage\033[29;1H");
}

static void
full_screen_frame(VteTerminal* terminal, enum FullScreenUpdate update, int shift)
{
        g_autoptr(GString) frame = g_string_new("\033[?25l");
        if (update >= PREFILL_BATCH) {
                framed_prompt_frame(frame, update, shift);
                vte_terminal_feed(terminal, frame->str, frame->len);
                return;
        }
        if (update >= MULTI_RESULT) {
                multi_result_frame(frame, update, shift);
                vte_terminal_feed(terminal, frame->str, frame->len);
                return;
        }
        gboolean const tool = paired_tools(update) || update == MERGED;
        gboolean const wrapped = update == SINGLE_RESULT || update == WRAPPED_TOOL || update == MIXED_TOOL;
        gboolean const merged = update == MERGED && shift;
        /* Vary the preview height independently of the inserted result. */
        int const preview_rows = update == SHORT_TOOL ? 1 : (wrapped || update == SHORT_RESULT ? 3 : 2);
        int const heading = 27 - preview_rows;
        if (shift && (update == WRAP || update == SHORT_TOOL || update == SHORT_RESULT))
                g_string_append_printf(frame, "\033[1;%dr\033[%dS\033[r", heading - 2, shift);
        if (shift && update == REWRITE)
                g_string_append(frame, "\033[24;r\033[24;1H\033M\033M\033M\033[r");
        for (int row = 1; row <= 26; ++row) {
                int const line = row + (update == REWRITE ? 0 : shift);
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
                if (line == heading || (tool && row == heading && !merged))
                        g_string_append(frame, RED);
                if (line < heading - 1 && !(line == heading - 2 && update == EDITED_WRAP))
                        g_string_append_printf(frame, "history %d", line);
                else if (line == heading && shift && update == REPEATED_TOOL)
                        /* The running command stays identical beneath a
                         * new paragraph which has no matching list marker. */
                        g_string_append(frame, "New paragraph");
                else if (line == heading && tool && shift)
                        g_string_append(frame, update == MIXED_TOOL ? "• Explored" : "• Ran first");
                else if (merged && line > heading) {
                        if (row == 21)
                                g_string_append(frame, "    • Ran second");
                        else if (row != 20 && row < 26)
                                g_string_append_printf(frame, "      └ result %d", row);
                }
                else if (row == heading && tool)
                        g_string_append(frame, update == MIXED_TOOL && !shift ? "• Running first" : "• Running second");
                else if (row > heading && tool)
                        g_string_append(frame, wrapped ? "      │ continuation" : "      └ preview");
                else if (line > heading && tool && shift && row < heading - 1)
                        g_string_append_printf(frame, "      └ result %d", row);
                else if (!tool && line >= heading && !(update == SPLIT_ANSWER && line == 27)) {
                        if (update == REWRITE && shift)
                                g_string_append_printf(frame, "completed %d", line);
                        else if (update == EDITED_WRAP && !shift)
                                g_string_append_printf(frame, "partial %d", line);
                        else
                                g_string_append_printf(frame, "answer %d", line);
                }
        }
        if (merged) {
                /* The completed command wraps onto one fewer line. */
                g_string_append(frame, "\033[27;1H\033[J" BLUE "Working now\033[30;1H> prompt"
                                "\033[31;1Hmodel usage\033[?25h\033[30;4H");
                vte_terminal_feed(terminal, frame->str, frame->len);
                return;
        }
        if (tool)
                g_string_append(frame, "\033[27;1H\033[J\033[28;1H" BLUE "Working\033[31;1H> prompt");
        else
                g_string_append(frame, "\033[27;1H\033[J\033[29;1H" BLUE "> prompt");
        g_string_append(frame, "\033[32;1H");
        if (update == REWRITE)
                g_string_append(frame, shift ? GREEN : "    ");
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
                [REPEATED_TOOL] = 5,
                [SPLIT_ANSWER] = 2, [REWRITE] = 1, [REPEATED] = 3, [MERGED] = 8,
                [MULTI_RESULT] = 9, [MULTI_INSERT] = 9, [MULTI_APPEND] = 10,
                [PARTIAL_HISTORY] = 9, [STATUS_DETAIL] = 9, [STATUS_REPAINT] = 9,
                [STATUS_EXPAND] = 9, [PREFILL_BATCH] = 3, [SPARSE_RESULTS] = 2, [WRAPPED_ACTIVITY] = 1
        };
        int const rows = displacements[update];
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        gint64 resume = 0;
        int history = -1, preview = -1, footer = -1, distance = 0;
        gboolean intermediate = FALSE, rewritten = FALSE, progressive = FALSE;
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
                        } else if (update == SPLIT_ANSWER) {
                                vte_terminal_feed(terminal, "\033[25;1H\033[2K\033[26;1H\033[2Kanswer 28\033[29;8H", -1);
                                resume = g_get_monotonic_time() + 25 * G_TIME_SPAN_MILLISECOND;
                        } else {
                                full_screen_frame(terminal, update, update == MULTI_APPEND ? rows - 1 : rows);
                        }
                        continue;
                }
                if ((update == MERGED || update == STATUS_EXPAND) && (green != history || blue != footer))
                        g_assert_cmpint(blue, ==, footer - height);
                else
                        g_assert_cmpint(blue, ==, footer);
                g_assert_cmpint(green, >=, 0);
                g_assert_cmpint(red - green, ==, preview - history);
                if (update == MULTI_RESULT || update == MULTI_INSERT || update == MULTI_APPEND) {
                        g_autoptr(GdkPixbuf) marks = pixel_strip(window, 31 * vte_terminal_get_char_width(terminal));
                        int const stride = gdk_pixbuf_get_rowstride(marks);
                        const guchar* first = gdk_pixbuf_read_pixels(marks) + (red + height / 2) * stride;
                        const guchar* last = first + 7 * height * stride;
                        if (green == history)
                                g_assert_cmpint(first[0], ==, 255);
                        g_assert_cmpint(first[1], >=, last[1]);
                        /* Append just as the first line switches. The bottom
                         * of the preview must keep moving in its old colour. */
                        if (update == MULTI_APPEND && !progressive && first[1] > last[1])
                                full_screen_frame(terminal, update, rows);
                        if (history - green < 2 * height)
                                g_assert_cmpint(last[0], ==, 255);
                        progressive |= first[1] > last[1];
                        if (history - green == rows * height) {
                                g_assert_true(progressive);
                                g_assert_cmpint(last[1], ==, 255);
                        }
                }
                if (paired_tools(update) || update == PARTIAL_HISTORY || update == STATUS_EXPAND) {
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
                        g_assert_cmpint(pixels % height, ==, 0);
                        if (history - green == rows * height)
                                g_assert_cmpint(pixels, ==, 2 * height);
                }
                if (resume && g_get_monotonic_time() >= resume) {
                        full_screen_frame(terminal, update, rows);
                        if (synchronized)
                                vte_terminal_feed(terminal, "\033[?2026l", -1);
                        resume = 0;
                }
                if (update == REWRITE) {
                        g_assert_cmpint(green, ==, history);
                        const guchar* usage = gdk_pixbuf_read_pixels(strip) +
                                (footer + 3 * height) * gdk_pixbuf_get_rowstride(strip);
                        if (usage[1] == 255 && !usage[0] && !usage[2]) {
                                rewritten = TRUE;
                                break;
                        }
                        continue;
                }
                g_assert_cmpint(history - green, >=, distance);
                distance = history - green;
                intermediate |= distance % height != 0;
                if (distance == rows * height)
                        break;
        }
        g_assert_cmpint(history, >=, 0);
        if (update == REWRITE) {
                g_assert_true(rewritten);
        } else {
                g_assert_cmpint(distance, ==, rows * height);
                g_assert_true(intermediate);
        }
        gtk_widget_destroy(window);
}

/* The Xfce extension is exported outside the public VTE headers. */
void vte_terminal_set_xfce_smooth_scroll_output(VteTerminal*, gboolean, guint, guint, guint);

void vte_terminal_set_xfce_smooth_scroll_wheel(VteTerminal*, gboolean, double, guint, guint);
void vte_terminal_delegate_selection_drag(VteTerminal*);

static void
drag_event(VteTerminal* terminal, GdkEventType type, int x, int y, guint state, gboolean down)
{
        GtkWidget* widget = GTK_WIDGET(terminal);
        GdkSeat* seat = gdk_display_get_default_seat(gtk_widget_get_display(widget));
        g_autoptr(GdkEvent) event = gdk_event_new(type);
        g_autoptr(GList) children = gdk_window_get_children(gtk_widget_get_window(widget));
        for (GList* child = children; child; child = child->next) {
                gpointer owner;
                gdk_window_get_user_data(child->data, &owner);
                if (owner == widget && gdk_window_is_input_only(child->data)) {
                        event->any.window = g_object_ref(child->data);
                        break;
                }
        }
        g_assert_nonnull(event->any.window);
        gdk_event_set_device(event, gdk_seat_get_pointer(seat));
        if (type == GDK_SCROLL) {
                event->scroll.x = x;
                event->scroll.y = y;
                event->scroll.direction = down ? GDK_SCROLL_DOWN : GDK_SCROLL_UP;
                event->scroll.state = state;
        } else if (type == GDK_MOTION_NOTIFY) {
                event->motion.x = x;
                event->motion.y = y;
                event->motion.state = state;
        } else {
                event->button.x = x;
                event->button.y = y;
                event->button.button = 1;
                event->button.state = state;
        }
        gtk_widget_event(widget, event);
}

static void
record_mouse_report(VteTerminal* terminal G_GNUC_UNUSED, const char* text, guint len, GString* reports)
{
        g_string_append_len(reports, text, len);
}

/* Start from a selection already handed to tmux. The in-between row
 * remains part of the gesture until the pointer crosses its midpoint. */
static void
check_edge_reports(VteTerminal* terminal, gboolean down, int x, int top, int h, int w)
{
        int const row = down ? vte_terminal_get_row_count(terminal) - 1 : 0;
        int const direction = down ? -1 : 1;
        int const edge = top + row * h + h / 2;
        int const inside = edge + direction * (h + h / 4);
        int const near_edge = edge + direction * (h - h / 4);
        g_autoptr(GString) reports = g_string_new(NULL);
        gulong handler = g_signal_connect(terminal, "commit", G_CALLBACK(record_mouse_report), reports);
        drag_event(terminal, GDK_MOTION_NOTIFY, x, edge, GDK_BUTTON1_MASK, down);
        drag_event(terminal, GDK_MOTION_NOTIFY, x + w, edge, GDK_BUTTON1_MASK, down);
        drag_event(terminal, GDK_MOTION_NOTIFY, x + w, near_edge, GDK_BUTTON1_MASK, down);
        drag_event(terminal, GDK_MOTION_NOTIFY, x + w, inside, GDK_BUTTON1_MASK, down);
        drag_event(terminal, GDK_MOTION_NOTIFY, x, edge, GDK_BUTTON1_MASK, down);
        drag_event(terminal, GDK_MOTION_NOTIFY, x + 2 * w, edge, GDK_BUTTON1_MASK, down);
        drag_event(terminal, GDK_BUTTON_RELEASE, x + 2 * w, edge, GDK_BUTTON1_MASK, down);
        g_signal_handler_disconnect(terminal, handler);
        /* Only entry, retreat, re-entry and the final column plus release. */
        g_autofree char* expected = g_strdup_printf(
                "\033[<32;15;%dM\033[<32;16;%dM\033[<32;15;%dM\033[<32;17;%dM\033[<0;17;%dm",
                row + 1, row + direction + 1, row + 1, row + 1, row + 1);
        g_assert_cmpstr(reports->str, ==, expected);
}

/* A red marker travels with the grid. In a different column, the green
 * selection edge must always be on the text row under the stationary mouse. */
static void
check_drag(gconstpointer data)
{
        int const mode = GPOINTER_TO_INT(data);
        gboolean const local = mode == 0, down = mode < 0, box = ABS(mode) == 2, release = mode == 3;
        VteTerminal* terminal = VTE_TERMINAL(vte_terminal_new());
        vte_terminal_set_xfce_smooth_scroll_wheel(terminal, TRUE, 6., 180, 80);
        GdkRGBA green = {0, 1, 0, 1}, black = {0, 0, 0, 1};
        vte_terminal_set_color_foreground(terminal, &green);
        vte_terminal_set_color_background(terminal, &black);
        GtkWidget* window = make_window(terminal);
        int const scale = gtk_widget_get_scale_factor(window);
        int const h = vte_terminal_get_char_height(terminal);
        int const w = vte_terminal_get_char_width(terminal);
        int const height = scale * h;
        int const marker = down ? 28 : 3, anchor = down ? 10 : 21, row = down ? 20 : 11;
        int const shift = down ? -6 : 6;
        GtkBorder pad;
        gtk_style_context_get_padding(gtk_widget_get_style_context(GTK_WIDGET(terminal)), GTK_STATE_FLAG_NORMAL, &pad);
        int const x = pad.left + 14 * w + 1, y = pad.top + row * h + h / 2;
        int const sample = pad.left + (down || box ? 9 : 18) * w;
        guint const mods = (box ? GDK_CONTROL_MASK : 0) | (local ? 0 : GDK_SHIFT_MASK);
        g_autoptr(GString) output = g_string_new(local ? "" : "\033[?1002h\033[?1006h");
        for (int line = -12; line < 32; ++line)
                g_string_append_printf(output, "%s%s%02d                        end",
                                       line == -12 ? "" : "\r\n", line == marker ? RED : "    ", line + 12);
        vte_terminal_feed(terminal, output->str, output->len);
        gint64 const deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        g_autoptr(GString) reports = g_string_new(NULL);
        int const start = (pad.top + marker * h) * scale;
        gboolean dragging = FALSE, sent = FALSE, fractional = FALSE, done = FALSE;
        while (!done && g_get_monotonic_time() < deadline) {
                if (!g_main_context_iteration(NULL, FALSE)) {
                        g_usleep(1000);
                        continue;
                }
                g_autoptr(GdkPixbuf) grid = pixel_strip(window, pad.left + 2 * w);
                int const pos = marker_y(grid, 0);
                if (!dragging) {
                        if (pos != start)
                                continue;
                        drag_event(terminal, GDK_BUTTON_PRESS, pad.left + 7 * w + 1,
                                   pad.top + anchor * h + h / 2, mods, down);
                        drag_event(terminal, GDK_MOTION_NOTIFY, x, y, mods | GDK_BUTTON1_MASK, down);
                        g_assert_true(vte_terminal_get_has_selection(terminal));
                        dragging = TRUE;
                        continue;
                }
                g_autoptr(GdkPixbuf) strip = pixel_strip(window, sample);
                int const stride = gdk_pixbuf_get_rowstride(strip);
                const guchar* pixels = gdk_pixbuf_read_pixels(strip);
                int const pointer = y * scale;
                if (!sent && pixels[pointer * stride + 1] != 255)
                        continue;
                if (!sent) {
                        if (!local)
                                vte_terminal_delegate_selection_drag(terminal);
                        if (ABS(mode) == 4) {
                                check_edge_reports(terminal, down, x, pad.top, h, w);
                                gtk_widget_destroy(window);
                                return;
                        }
                        drag_event(terminal, GDK_SCROLL, x, y, GDK_BUTTON1_MASK, down);
                        if (release)
                                g_signal_connect(terminal, "commit", G_CALLBACK(record_mouse_report), reports);
                        if (!local) {
                                /* tmux immediately paints its final selection in reverse video. */
                                g_string_printf(output, "\033[6%c", down ? 'S' : 'T');
                                for (int r = MIN(row, anchor + shift); r <= MAX(row, anchor + shift); ++r) {
                                        int left = box ? 7 : 0, right = box ? 15 : 40;
                                        if (!box && r == MIN(row, anchor + shift))
                                                left = down ? 7 : 14;
                                        if (!box && r == MAX(row, anchor + shift))
                                                right = down ? 14 : 7;
                                        g_string_append_printf(output, "\033[%d;%dH\033[7m%*s\033[0m", r + 1, left + 1, right - left, "");
                                }
                                g_string_append_printf(output, "\033[%d;15H", row + 1);
                                vte_terminal_feed(terminal, output->str, output->len);
                        }
                        sent = TRUE;
                        continue;
                }
                g_assert_cmpint(pos, >=, 0);
                int const delta = pos - start;
                int const within = ((h / 2) * scale - delta + 8 * height) % height;
                int const edge = pointer - within + (down ? height - 1 : 0);
                g_assert_cmpint(pixels[edge * stride + 1], ==, 255);
                g_assert_cmpint(pixels[(edge + (down ? 1 : -1)) * stride + 1], ==, 0);
                int const fixed = pos + (anchor - marker) * height + (down ? 0 : (box ? height : 0) - 1);
                g_assert_cmpint(pixels[fixed * stride + 1], ==, 255);
                g_assert_cmpint(pixels[(fixed + (down ? -1 : 1)) * stride + 1], ==, 0);
                fractional |= delta % height != 0;
                if (release && fractional && delta >= height && delta < 4 * height) {
                        /* The retained selection should end on the visible cell.
                         * No other mouse reports should be emitted by the ticks. */
                        int const top = pos - (marker + shift) * height;
                        int const target = 1 + (pointer - top) / height;
                        g_autofree char* expected = g_strdup_printf("\033[<32;15;%dM\033[<0;15;%dm", target, target);
                        drag_event(terminal, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK, down);
                        g_assert_cmpstr(reports->str, ==, expected);
                        done = TRUE;
                } else {
                        done = !release && delta == shift * height;
                }
        }
        g_assert_true(done);
        g_assert_true(fractional);
        if (!release)
                drag_event(terminal, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK, down);
        gtk_widget_destroy(window);
}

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
        g_test_add_data_func("/live-scroll/drag/edge-up", GINT_TO_POINTER(4), check_drag);
        g_test_add_data_func("/live-scroll/drag/edge-down", GINT_TO_POINTER(-4), check_drag);
        g_test_add_data_func("/live-scroll/drag/release", GINT_TO_POINTER(3), check_drag);
        g_test_add_data_func("/live-scroll/drag/history", GINT_TO_POINTER(0), check_drag);
        g_test_add_data_func("/live-scroll/drag/tmux-up", GINT_TO_POINTER(1), check_drag);
        g_test_add_data_func("/live-scroll/drag/tmux-down", GINT_TO_POINTER(-1), check_drag);
        g_test_add_data_func("/live-scroll/drag/box-up", GINT_TO_POINTER(2), check_drag);
        g_test_add_data_func("/live-scroll/drag/box-down", GINT_TO_POINTER(-2), check_drag);
        g_test_add_data_func("/live-scroll/inline-commit", GINT_TO_POINTER(TRUE), check_insert);
        g_test_add_data_func("/live-scroll/split-commit", GINT_TO_POINTER(2), check_insert);
        g_test_add_data_func("/live-scroll/insert/paragraph", GINT_TO_POINTER(3), check_insert);
        g_test_add_data_func("/live-scroll/insert/sync-commit", GINT_TO_POINTER(4), check_insert);
        g_test_add_data_func("/live-scroll/reverse-index", GINT_TO_POINTER(FALSE), check_insert);
        g_test_add_data_func("/live-scroll/insert/reveal", GINT_TO_POINTER(1), check_insert_reveal);
        g_test_add_data_func("/live-scroll/insert/append", GINT_TO_POINTER(2), check_insert_reveal);
        g_test_add_data_func("/live-scroll/insert/tools", "\033[13;r\033[13;1H\033[6T\033[r", check_insert_tools);
        g_test_add_data_func("/live-scroll/insert/tools-short", "\033[13;r\033[13;1H\033[2T\033[r", check_insert_tools);
        g_test_add_data_func("/live-scroll/insert/tools-repaint", "", check_insert_tools);
        g_test_add_func("/live-scroll/copy/logical-lines", check_logical_copy);
        g_test_add_func("/live-scroll/insert/overflow", check_insert_overflow);
        g_test_add_data_func("/live-scroll/first-overflow", GINT_TO_POINTER(TRUE), check_first_overflow);
        g_test_add_data_func("/live-scroll/repaint-overflow", GINT_TO_POINTER(FALSE), check_first_overflow);
        g_test_add_data_func("/live-scroll/stream/wrap", GINT_TO_POINTER(1), check_stream);
        g_test_add_data_func("/live-scroll/stream/paragraph", GINT_TO_POINTER(2), check_stream);
        g_test_add_data_func("/live-scroll/stream/repaint", GINT_TO_POINTER(-2), check_stream);
        g_test_add_data_func("/live-scroll/stream/burst", GINT_TO_POINTER(5), check_stream);
        g_test_add_func("/live-scroll/stream/moving-footer", check_moving_footer);
        g_test_add_data_func("/live-scroll/stream/prefill-batch", GINT_TO_POINTER(PREFILL_BATCH), check_full_screen);
        g_test_add_data_func("/live-scroll/stream/sparse-results", GINT_TO_POINTER(SPARSE_RESULTS), check_full_screen);
        g_test_add_data_func("/live-scroll/stream/wrapped-activity", GINT_TO_POINTER(WRAPPED_ACTIVITY), check_full_screen);
        g_test_add_data_func("/live-scroll/full/wrap", GINT_TO_POINTER(WRAP), check_full_screen);
        g_test_add_data_func("/live-scroll/full/edited-wrap", GINT_TO_POINTER(EDITED_WRAP), check_full_screen);
        g_test_add_data_func("/live-scroll/full/short-tool", GINT_TO_POINTER(SHORT_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/two-line-tool", GINT_TO_POINTER(TWO_LINE_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/single-result", GINT_TO_POINTER(SINGLE_RESULT), check_full_screen);
        g_test_add_data_func("/live-scroll/full/short-result", GINT_TO_POINTER(SHORT_RESULT), check_full_screen);
        g_test_add_data_func("/live-scroll/full/wrapped-tool", GINT_TO_POINTER(WRAPPED_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/mixed-tool", GINT_TO_POINTER(MIXED_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/repeated-tool", GINT_TO_POINTER(REPEATED_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/split-answer", GINT_TO_POINTER(SPLIT_ANSWER), check_full_screen);
        g_test_add_data_func("/live-scroll/full/rewrite", GINT_TO_POINTER(REWRITE), check_full_screen);
        g_test_add_data_func("/live-scroll/full/repeated", GINT_TO_POINTER(REPEATED), check_full_screen);
        g_test_add_data_func("/live-scroll/full/merged", GINT_TO_POINTER(MERGED), check_full_screen);
        g_test_add_data_func("/live-scroll/full/multi-result", GINT_TO_POINTER(MULTI_RESULT), check_full_screen);
        g_test_add_data_func("/live-scroll/full/multi-insert", GINT_TO_POINTER(MULTI_INSERT), check_full_screen);
        g_test_add_data_func("/live-scroll/full/multi-append", GINT_TO_POINTER(MULTI_APPEND), check_full_screen);
        g_test_add_data_func("/live-scroll/full/partial-history", GINT_TO_POINTER(PARTIAL_HISTORY), check_full_screen);
        g_test_add_data_func("/live-scroll/full/status-detail", GINT_TO_POINTER(STATUS_DETAIL), check_full_screen);
        g_test_add_data_func("/live-scroll/full/status-repaint", GINT_TO_POINTER(STATUS_REPAINT), check_full_screen);
        g_test_add_data_func("/live-scroll/full/status-expand", GINT_TO_POINTER(STATUS_EXPAND), check_full_screen);
        g_test_add_data_func("/live-scroll/sync/tool", GINT_TO_POINTER(SYNCHRONIZED_TOOL), check_full_screen);
        g_test_add_data_func("/live-scroll/sync/no-animation", GINT_TO_POINTER(PLAIN), check_sync_output);
        g_test_add_data_func("/live-scroll/sync/timeout", GINT_TO_POINTER(TIMED_OUT), check_sync_output);
        g_test_add_data_func("/live-scroll/sync/reset", GINT_TO_POINTER(RESET), check_sync_output);
        g_test_add_data_func("/live-scroll/sync/screen-switch", GINT_TO_POINTER(SCREEN_SWITCH), check_sync_output);
        return g_test_run();
}
