/* SPDX-License-Identifier: LGPL-3.0-or-later */

#include "../silkvte-version.h"

/* These controls are private to the GTK 3 renderer and the Xfce integration. */
extern void vte_terminal_set_xfce_smooth_scroll_output(VteTerminal*, gboolean, guint, guint, guint);
extern void vte_terminal_set_xfce_smooth_scroll_wheel(VteTerminal*, gboolean, double, guint, guint);

typedef struct {
        VteTerminal* pane[2];
        GtkButton* play;
        guint timer;
        guint line;
        gboolean forwarding;
} Demo;

enum { HISTORY = 96, TOTAL = 320 };

static void
feed(Demo* demo, guint count)
{
        static char const* const albums[] = {"Coast", "Forest", "Mountains", "City"};
        g_autoptr(GString) output = g_string_new(demo->line ? "" : "\033[?25l");
        while (count-- && demo->line < TOTAL) {
                guint n = ++demo->line;
                if ((n - 1) % 16 == 0)
                        g_string_append_printf(output, "\033[1;38;2;123;202;255m  Album %02u   %s\033[0m\r\n",
                                               (n - 1) / 16 + 1, albums[((n - 1) / 16) % G_N_ELEMENTS(albums)]);
                g_string_append_printf(output, "  \033[38;2;96;216;170m✓\033[0m  photo-%03u.webp   %3u KiB   %2u ms\r\n",
                                       n, 60 + n * 71 % 240, 8 + n * 13 % 51);
        }
        if (demo->line == TOTAL)
                g_string_append(output, "\033[1m  Gallery ready   320 photos in 20 albums\033[0m\r\n");
        for (guint i = 0; i < 2; i++)
                vte_terminal_feed(demo->pane[i], output->str, output->len);
}

static gboolean
advance(gpointer data)
{
        Demo* demo = data;
        /* Mix steady output with small bursts. Both panes receive identical bytes. */
        feed(demo, demo->line % 16 == 10 ? 6 : 1);
        if (demo->line < TOTAL)
                return G_SOURCE_CONTINUE;

        demo->timer = 0;
        gtk_button_set_label(demo->play, "Replay");
        return G_SOURCE_REMOVE;
}

static void
pause_stream(Demo* demo)
{
        g_clear_handle_id(&demo->timer, g_source_remove);
        for (guint i = 0; i < 2; i++)
                vte_terminal_set_scroll_on_output(demo->pane[i], FALSE);
        gtk_button_set_label(demo->play, "Resume");
}

static void
toggle(GtkButton* button, Demo* demo)
{
        if (demo->timer) {
                pause_stream(demo);
                return;
        }
        if (demo->line == TOTAL) {
                for (guint i = 0; i < 2; i++)
                        vte_terminal_reset(demo->pane[i], TRUE, TRUE);
                demo->line = 0;
        }
        for (guint i = 0; i < 2; i++)
                vte_terminal_set_scroll_on_output(demo->pane[i], TRUE);
        if (!demo->line)
                feed(demo, HISTORY);
        gtk_button_set_label(button, "Pause");
        demo->timer = g_timeout_add(85, advance, demo);
}

static gboolean
mirror_scroll(GtkWidget* from, GdkEventScroll* event, Demo* demo)
{
        if (demo->forwarding)
                return FALSE;
        if (demo->timer)
                pause_stream(demo);

        guint other = from == GTK_WIDGET(demo->pane[0]) ? 1 : 0;
        GtkWidget* to = GTK_WIDGET(demo->pane[other]);
        GdkEvent* copy = gdk_event_copy((GdkEvent*)event);
        g_set_object(&copy->scroll.window, gtk_widget_get_window(to));
        demo->forwarding = TRUE;
        gtk_widget_event(to, copy);
        demo->forwarding = FALSE;
        gdk_event_free(copy);
        return FALSE;
}

static void
match_wheel_distance(VteTerminal* terminal, GtkAllocation* allocation, gpointer data)
{
        /* The whole-row path moves ceil(visible rows / 10) per notch. */
        glong rows = vte_terminal_get_row_count(terminal);
        vte_terminal_set_xfce_smooth_scroll_wheel(terminal, TRUE, MAX(1, (rows + 9) / 10), 155, 200);
}

static GtkWidget*
pane(Demo* demo, guint index)
{
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        GtkWidget* title = gtk_label_new(NULL);
        gtk_label_set_markup(GTK_LABEL(title), index ? "<b>SilkVTE</b>   Smooth scrolling"
                                                      : "<b>VTE</b>   Whole rows");
        gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 0);

        VteTerminal* terminal = demo->pane[index] = VTE_TERMINAL(vte_terminal_new());
        GdkRGBA background = {0.045, 0.065, 0.095, 1};
        GdkRGBA foreground = {0.85, 0.89, 0.94, 1};
        vte_terminal_set_colors(terminal, &foreground, &background, NULL, 0);
        vte_terminal_set_size(terminal, 44, 24);
        vte_terminal_set_enable_fallback_scrolling(terminal, TRUE);
        vte_terminal_set_xfce_smooth_scroll_output(terminal, index == 1, 50, 70, 20);
        if (index == 1)
                g_signal_connect_after(terminal, "size-allocate", G_CALLBACK(match_wheel_distance), NULL);
        else
                vte_terminal_set_xfce_smooth_scroll_wheel(terminal, FALSE, 0, 0, 0);
        g_signal_connect(terminal, "scroll-event", G_CALLBACK(mirror_scroll), demo);
        gtk_box_pack_start(GTK_BOX(box), GTK_WIDGET(terminal), TRUE, TRUE, 0);
        return box;
}

int
main(int argc, char** argv)
{
        if (argc == 2 && g_str_equal(argv[1], "--version")) {
                g_print("%s\n", silkvte_get_build_identity());
                return 0;
        }
        gtk_init(&argc, &argv);
        Demo demo = {0};
        GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(window), "SilkVTE  ·  Scrolling comparison");
        gtk_window_set_default_size(GTK_WINDOW(window), 960, 560);
        gtk_container_set_border_width(GTK_CONTAINER(window), 12);
        g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

        GtkWidget* layout = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        GtkWidget* panes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_set_homogeneous(GTK_BOX(panes), TRUE);
        for (guint i = 0; i < 2; i++)
                gtk_box_pack_start(GTK_BOX(panes), pane(&demo, i), TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(layout), panes, TRUE, TRUE, 0);

        GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* hint = gtk_label_new("Sample gallery build   ·   Scroll either pane to pause and compare the same history.");
        gtk_box_pack_start(GTK_BOX(bar), hint, FALSE, FALSE, 0);
        demo.play = GTK_BUTTON(gtk_button_new());
        gtk_widget_set_size_request(GTK_WIDGET(demo.play), 100, -1);
        g_signal_connect(demo.play, "clicked", G_CALLBACK(toggle), &demo);
        gtk_box_pack_end(GTK_BOX(bar), GTK_WIDGET(demo.play), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(layout), bar, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(window), layout);
        gtk_widget_show_all(window);
        toggle(demo.play, &demo);
        gtk_main();
        g_clear_handle_id(&demo.timer, g_source_remove);
        return 0;
}
