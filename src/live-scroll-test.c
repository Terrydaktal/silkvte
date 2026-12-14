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

int
main(int argc, char** argv)
{
        g_test_init(&argc, &argv, NULL);
        if (!gtk_init_check(&argc, &argv))
                return 77;
        g_test_add_func("/live-scroll/reverse-index", check_reverse_index);
        return g_test_run();
}
