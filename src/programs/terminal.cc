/* Terminal, with tabs.
 *
 * cheetah-terminal [--new-window] [--cwd DIR] [-e COMMAND LINE | -x PROGRAM ARGS…] */
#include "ui.h"

#include <cmath>
#include <csignal>
#include <unistd.h>
#include <vte/vte.h>

struct Palette { const char *name, *text, *back; };
static const Palette PALETTES[] = { { "Basic", "#000000", "#ffffff" }, { "Pro", "#f2f2f2", "#14171c" }, { "Paper", "#2e2a24", "#f8f2dc" }, { "Green Screen", "#33ff66", "#0a140c" }, { "Aqua", "#ffffff", "#1c3f77" } };
static const char *ANSI[] = { "#000000", "#b21818", "#18a018", "#a86a00", "#1f4fc4", "#a020a8", "#148c9c", "#b8b8b8", "#606060", "#ee3b3b", "#2fc82f", "#e0b000", "#4a80ff", "#d850e0", "#28bccc", "#ffffff" };
static const char *URL = "(?:https?|ftp|file)://[^\\s<>\"'`]+[^\\s<>\"'`.,;:!?)\\]}]";
static const guint32 MULTILINE = 0x00000400, CASELESS = 0x00000008;    // of PCRE2, which every pattern needs, or wants here

static GdkRGBA colour(const Str &s) { GdkRGBA c = {}; gdk_rgba_parse(&c, s.c_str()); return c; }
static Str shell() { return take(vte_get_user_shell()); }

struct TerminalWindow;

/* It lives as long as its widget, w; gone is set when that is destroyed. */
struct Tab : Obj {
    TerminalWindow *win;
    GPid pid = 0;
    Strs argv;
    GtkWidget *w, *bar, *title;
    Ref<GtkWidget> head;
    VteTerminal *v;
    bool gone = false;

    Tab(TerminalWindow *win, const Strs &argv, const Str &cwd);
    static Tab *of(GtkWidget *w) { return w ? (Tab *)g_object_get_data(G_OBJECT(w), "cheetah-tab") : nullptr; }
    void feed(const Str &text) { if (!gone) vte_terminal_feed_child(v, text.data(), (gssize)text.size()); }
    void dress();
    Str busy();
    Str cwd();
    Str program() { Str s = argv.empty() ? shell() : argv[0]; return base_name(argv.empty() && s.empty() ? "Terminal" : s); }
    void retitle();
    void exited(int status);
    bool press(GdkEventButton *e);
    void open_link(const Str &u);
};

struct Terminal : App {
    GtkWidget *prefs = nullptr;
    Terminal() { ident = "org.cheetah.Terminal"; name = "Terminal"; icon = "cheetah-terminal"; blurb = "The command line, in a window."; help_topic = "apps"; has_preferences = true; create(G_APPLICATION_HANDLES_COMMAND_LINE); }

    Items menus() override
    {
        return { { "Shell", Items{ { "New Window", "app.new", "<Primary><Shift>n" }, { "New Tab", "win.new-tab", "<Primary><Shift>t" }, nullptr, { "Close Tab", "win.close-tab", "<Primary><Shift>w" }, { "Close Window", "win.close", "<Primary><Shift>q" } } },
                 { "Edit", Items{ { "Copy", "win.copy", "<Primary><Shift>c" }, { "Paste", "win.paste", "<Primary><Shift>v" }, { "Select All", "win.select-all", "<Primary><Shift>a" }, nullptr, { "Find…", "win.find", "<Primary><Shift>f" }, { "Find Next", "win.find-next", "<Primary><Shift>g" }, { "Find Previous", "win.find-previous", "<Primary><Shift>h" }, nullptr, { "Clear", "win.clear", "<Primary><Shift>k" } } },
                 { "View", Items{ { "Bigger", "win.bigger", "<Primary>plus" }, { "Smaller", "win.smaller", "<Primary>minus" }, { "Normal Size", "win.normal-size", "<Primary>0" } } },
                 { "Window", Items{ { "Minimize", "win.minimize", "<Super>m" }, { "Zoom", "win.zoom" }, nullptr, { "Next Tab", "win.next-tab" }, { "Previous Tab", "win.previous-tab" }, nullptr, { "Bring All to Front", "app.front" } } }, HELP };
    }

    void actions() override { act("new", [this] { fresh(); }); }

    void startup() override
    {
        auto keys = [this](const Str &action, Vec<const char *> k) { k.push_back(nullptr); gtk_application_set_accels_for_action(app, action.c_str(), k.data()); };
        keys("app.quit", {});                                           // Ctrl+Q belongs to the programs inside
        keys("win.bigger", { "<Primary>plus", "<Primary>equal" });
        for (int n = 1; n < 10; n++) keys(fmt("win.tab-%d", n), { fmt("<Alt>%d", n).c_str() });
    }

    int command_line(GApplicationCommandLine *cl, const Strs &args) override;
    void fresh();
    void act_preferences() override;
};

struct TerminalWindow : Window {
    GtkWidget *nb;
    int head = 0, watch;
    Vec<Str> worn;
    Str last;

    TerminalWindow(Terminal *app, const Strs &argv = {}, const Str &cwd = "");
    void destroyed() override { conf.unwatch(watch); }
    GtkNotebook *book() { return GTK_NOTEBOOK(nb); }
    Tab *tab() { return gone ? nullptr : Tab::of(gtk_notebook_get_nth_page(book(), gtk_notebook_get_current_page(book()))); }
    Vec<Tab *> tabs() { Vec<Tab *> all; for (int i = 0; !gone && i < gtk_notebook_get_n_pages(book()); i++) all.push_back(Tab::of(gtk_notebook_get_nth_page(book(), i))); return all; }
    Vec<Str> look() { Vec<Str> now; for (auto *k : { "font", "foreground", "background", "opacity", "scrollback", "bell", "cursor" }) now.push_back(k == Str("opacity") ? real_text(conf.real("terminal", k)) : k == Str("scrollback") ? fmt("%d", conf.whole("terminal", k)) : k == Str("bell") ? yes(conf.flag("terminal", k)) : conf.text("terminal", k)); return now; }
    void dress();
    void hints();
    void open_tab(const Strs &argv, const Str &cwd);
    void pages();
    void make_room();
    void remove_tab(Tab *t);
    void close_tab(Tab *t);
    void hangup(Tab *t) { kill(t->pid, SIGHUP); }
    void retitle();
    void update() { if (Tab *t = tab()) enable("copy", vte_terminal_get_has_selection(t->v)); }
    bool on_close() override;
    bool keys(GdkEventKey *e);
    void act_copy() override { vte_terminal_copy_clipboard_format(tab()->v, VTE_FORMAT_TEXT); }
    void act_paste() override { vte_terminal_paste_clipboard(tab()->v); }
    void act_select_all() override { vte_terminal_select_all(tab()->v); }
    void new_tab() { open_tab({}, tab()->cwd()); }
    void step(int by) { int n = gtk_notebook_get_n_pages(book()); gtk_notebook_set_current_page(book(), (gtk_notebook_get_current_page(book()) + by + n) % n); }
    void zoom(double k);
    void find();
    void find_previous() { if (!vte_terminal_search_find_previous(tab()->v)) gtk_widget_error_bell(widget()); }
    void find_next() { if (!vte_terminal_search_find_next(tab()->v)) gtk_widget_error_bell(widget()); }
};

/* ---- one tab ---- */
Tab::Tab(TerminalWindow *window, const Strs &a, const Str &dir) : win(window), argv(a)
{
    hold();
    w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    g_object_set_data_full(G_OBJECT(w), "cheetah-tab", this, [](gpointer t) { ((Tab *)t)->drop(); });
    on(w, "destroy", [this] { gone = true; });
    GtkWidget *x = mk(VTE_TYPE_TERMINAL, { { "allow-hyperlink", true }, { "scroll-on-output", false }, { "scroll-on-keystroke", true } });
    v = VTE_TERMINAL(x);
    vte_terminal_set_mouse_autohide(v, true);
    dress();
    VteRegex *r = vte_regex_new_for_match(URL, -1, MULTILINE, nullptr);
    int url = vte_terminal_match_add_regex(v, r, 0);
    vte_regex_unref(r);
    vte_terminal_match_set_cursor_name(v, url, "pointer");
    auto *adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(v));
    bar = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, adj); gtk_widget_set_margin_bottom(bar, 15);
    on(adj, "changed", [bar = Ref<GtkWidget>(bar)](GtkAdjustment *a) { gtk_widget_set_sensitive(bar, gtk_adjustment_get_upper(a) > gtk_adjustment_get_page_size(a)); });
    pack(w, x, true); pack(w, bar);
    title = label(program(), "", { .width = 12, .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
    GtkWidget *shut = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU); style(shut, "flat"); gtk_button_set_relief(GTK_BUTTON(shut), GTK_RELIEF_NONE);
    on(shut, "clicked", [this] { win->close_tab(this); });
    head = hbox({ title, shut }, { .spacing = 2 }); gtk_widget_show_all(head);
    on(v, "child-exited", [this](VteTerminal *, int status) { if (!gone) exited(status); });
    on(v, "window-title-changed", [this] { if (!gone) retitle(); });
    on(v, "current-directory-uri-changed", [this] { if (!gone) retitle(); });
    on(v, "selection-changed", [this] { if (!gone) win->update(); });
    on(v, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });
    on(v, "char-size-changed", [this] { if (!gone) win->hints(); });
    on(v, "bell", [this] { if (!gone) gtk_window_set_urgency_hint(win->w, !gtk_window_is_active(win->w)); });
    takes_files(x, [this](Strs ps) { Strs q; for (auto &p : ps) q.push_back(shell_quote(p)); feed(join(" ", q) + " "); });
    const char *env[] = { "TERM=xterm-256color", "COLORTERM=truecolor", "TERM_PROGRAM=Cheetah", nullptr };
    Str own_shell = shell(), folder = !dir.empty() && is_dir(dir) ? dir : home();
    Vec<char *> cmd;
    if (argv.empty()) cmd.push_back(own_shell.empty() ? (char *)"/bin/sh" : own_shell.data());
    else for (auto &s : argv) cmd.push_back(s.data());
    cmd.push_back(nullptr);
    vte_terminal_spawn_async(v, VTE_PTY_DEFAULT, folder.c_str(), cmd.data(), (char **)env, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, -1, nullptr, [](VteTerminal *v, GPid pid, GError *e, gpointer data) {
        Keep<Tab> t((Tab *)data);
        t->drop();                                                      // the one held for this call
        if (!e) t->pid = pid;
        else if (v && !t->gone) { Str s = fmt("\r\nThe program could not be started: %s\r\n", e->message); vte_terminal_feed(v, s.data(), (gssize)s.size()); }
    }, (hold(), this));
    gtk_widget_show_all(w);
}

void Tab::dress()
{
    PangoFontDescription *d = pango_font_description_from_string(conf.text("terminal", "font").c_str());
    vte_terminal_set_font(v, d);
    pango_font_description_free(d);
    GdkRGBA text = colour(conf.text("terminal", "foreground")), back = colour(conf.text("terminal", "background")), ansi[16];
    back.alpha = MAX(.3, MIN(1, conf.real("terminal", "opacity")));
    for (int i = 0; i < 16; i++) ansi[i] = colour(ANSI[i]);
    vte_terminal_set_colors(v, &text, &back, ansi, 16);
    vte_terminal_set_color_cursor(v, nullptr); vte_terminal_set_bold_is_bright(v, false);
    vte_terminal_set_scrollback_lines(v, conf.whole("terminal", "scrollback")); vte_terminal_set_audible_bell(v, conf.flag("terminal", "bell"));
    Str c = conf.text("terminal", "cursor");
    vte_terminal_set_cursor_shape(v, c == "beam" ? VTE_CURSOR_SHAPE_IBEAM : c == "underline" ? VTE_CURSOR_SHAPE_UNDERLINE : VTE_CURSOR_SHAPE_BLOCK);
}

/* The name of the program running in front of the shell, if any. */
Str Tab::busy()
{
    VtePty *p = gone ? nullptr : vte_terminal_get_pty(v);
    if (!p || pid <= 0) return "";
    pid_t front = tcgetpgrp(vte_pty_get_fd(p));
    if (front <= 0 || front == pid) return "";
    try { return strip(valid(read_file(fmt("/proc/%d/comm", front)))); } catch (const Trouble &) { return ""; }
}

Str Tab::cwd()
{
    if (Str u = gone ? "" : get_text(v, "current-directory-uri"); !u.empty())
        if (char *p = g_filename_from_uri(u.c_str(), nullptr, nullptr)) return take(p);
    return take(g_file_read_link(fmt("/proc/%d/cwd", pid).c_str(), nullptr));
}

void Tab::retitle()
{
    Str t = get_text(v, "window-title");
    set_label(title, t.empty() ? program() : t); win->retitle();
}

void Tab::exited(int status)
{
    pid = 0;
    if (!argv.empty() && status) { const char *s = "\r\n[The program ended. Close this window when you are done.]\r\n"; vte_terminal_feed(v, s, -1); return; }
    win->remove_tab(this);
}

bool Tab::press(GdkEventButton *e)
{
    int tag;
    Str link = take(vte_terminal_hyperlink_check_event(v, (GdkEvent *)e));
    if (link.empty()) link = take(vte_terminal_match_check_event(v, (GdkEvent *)e, &tag));
    if (e->button == 1 && e->state & GDK_CONTROL_MASK && !link.empty()) { open_link(link); return true; }
    if (e->button != 3) return false;
    GtkWidget *m = gtk_menu_new();
    auto row = [&](const char *text, std::function<void()> fn) {
        GtkWidget *i = gtk_menu_item_new_with_label(text);
        on(i, "activate", [me = Keep<Tab>(this), fn] { if (!me->gone) fn(); }); gtk_menu_shell_append(GTK_MENU_SHELL(m), i);
        return i;
    };
    auto line = [&] { gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new()); };
    if (!link.empty()) { row("Open Link", [this, link] { open_link(link); }); row("Copy Link", [link] { copy_text(link); }); line(); }
    gtk_widget_set_sensitive(row("Copy", [this] { win->act_copy(); }), vte_terminal_get_has_selection(v));
    row("Paste", [this] { win->act_paste(); }); row("Select All", [this] { win->act_select_all(); }); line();
    row("New Tab", [this] { win->new_tab(); }); row("Open Folder in Finder", [this] { Str c = cwd(); spawn({ "cheetah-finder", c.empty() ? home() : c }); });
    gtk_widget_show_all(m); gtk_menu_attach_to_widget(GTK_MENU(m), GTK_WIDGET(v), nullptr); gtk_menu_popup_at_pointer(GTK_MENU(m), (GdkEvent *)e);
    return true;
}

void Tab::open_link(const Str &u)
{
    Err e;
    if (!gtk_show_uri_on_window(win->w, u.c_str(), gtk_get_current_event_time(), &e)) alert(win, "The link could not be opened.", e.text());
}

/* ---- a window ---- */
TerminalWindow::TerminalWindow(Terminal *a, const Strs &argv, const Str &cwd) : Window(a, "Terminal")
{
    GdkScreen *screen = gtk_widget_get_screen(widget());
    GdkVisual *see = gdk_screen_get_rgba_visual(screen);
    gtk_widget_set_visual(widget(), see ? see : gdk_screen_get_system_visual(screen));
    nb = mk(GTK_TYPE_NOTEBOOK, { { "show-border", false }, { "scrollable", true }, { "show-tabs", false } });
    on(nb, "switch-page", [this] { idle([me = Keep<TerminalWindow>(this)] { if (me->gone) return; me->retitle(); me->update(); if (Tab *t = me->tab()) gtk_widget_grab_focus(GTK_WIDGET(t->v)); }); });
    for (auto *s : { "page-added", "page-removed", "page-reordered" }) on(nb, s, [this] { if (!gone) pages(); });
    pack(box, nb, true);
    on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return keys(e); }); on(nb, "size-allocate", [this] { retitle(); });
    for (int n = 1; n < 10; n++) act(fmt("tab-%d", n).c_str(), [this, n] { gtk_notebook_set_current_page(book(), n - 1); });
    act("new-tab", [this] { new_tab(); }); act("close-tab", [this] { close_tab(tab()); });
    act("clear", [this] { vte_terminal_reset(tab()->v, true, true); tab()->feed("\x0c"); });
    act("next-tab", [this] { step(1); }); act("previous-tab", [this] { step(-1); });
    act("bigger", [this] { zoom(1.1); }); act("smaller", [this] { zoom(1 / 1.1); }); act("normal-size", [this] { zoom(0); });
    act("find", [this] { find(); }); act("find-previous", [this] { find_previous(); }); act("find-next", [this] { find_next(); });
    worn = look(); watch = conf.watch([this] { dress(); });
    open_tab(argv, cwd);
    VteTerminal *v = tab()->v;
    show_all();
    vte_terminal_set_size(v, conf.whole("terminal", "columns"), conf.whole("terminal", "rows"));
    hints();
    gtk_widget_grab_focus(GTK_WIDGET(v));
}

/* Some setting changed. Most are not about the Terminal. */
void TerminalWindow::dress()
{
    auto now = look();
    if (now == worn) return;
    worn = now;
    for (auto *t : tabs()) t->dress();
    hints();
}

/* Resize by whole characters. */
void TerminalWindow::hints()
{
    Tab *t = tab();
    if (!t) return;
    GdkGeometry g = {};
    GtkBorder p;
    int natural;
    g.width_inc = MAX(1, (int)vte_terminal_get_char_width(t->v)); g.height_inc = MAX(1, (int)vte_terminal_get_char_height(t->v));
    gtk_style_context_get_padding(gtk_widget_get_style_context(GTK_WIDGET(t->v)), gtk_widget_get_state_flags(GTK_WIDGET(t->v)), &p);
    gtk_widget_get_preferred_width(t->bar, nullptr, &natural);
    g.base_width = p.left + p.right + natural; g.base_height = p.top + p.bottom + head;
    g.min_width = g.base_width + g.width_inc * 20; g.min_height = g.base_height + g.height_inc * 4;
    gtk_window_set_geometry_hints(w, nullptr, &g, (GdkWindowHints)(GDK_HINT_RESIZE_INC | GDK_HINT_MIN_SIZE | GDK_HINT_BASE_SIZE));
}

void TerminalWindow::open_tab(const Strs &argv, const Str &cwd)
{
    Tab *t = new Tab(this, argv, cwd);
    int n = gtk_notebook_append_page(book(), t->w, t->head);
    gtk_notebook_set_tab_reorderable(book(), t->w, true); gtk_container_child_set(GTK_CONTAINER(nb), t->w, "tab-expand", TRUE, nullptr);
    gtk_notebook_set_current_page(book(), n);
    gtk_widget_grab_focus(GTK_WIDGET(t->v));
}

void TerminalWindow::pages()
{
    int n = gtk_notebook_get_n_pages(book());
    if (gtk_notebook_get_show_tabs(book()) != (n > 1)) { gtk_notebook_set_show_tabs(book(), n > 1); idle([me = Keep<TerminalWindow>(this)] { me->make_room(); }); }
    hints();
}

/* The window grows by the height of the tabs, so that no lines are lost to them. */
void TerminalWindow::make_room()
{
    if (!tab() || !gtk_widget_get_mapped(widget())) return;
    auto high = [](GtkWidget *x) { int n; gtk_widget_get_preferred_height(x, nullptr, &n); return n; };
    int was = head, most = 0, W, H;
    for (auto *t : tabs()) most = MAX(most, high(t->w));
    head = high(nb) - most;
    hints();
    if (!gtk_window_is_maximized(w)) { gtk_window_get_size(w, &W, &H); gtk_window_resize(w, W, H + head - was); }
}

void TerminalWindow::remove_tab(Tab *t)
{
    if (gone) return;
    int n = t->gone ? -1 : gtk_notebook_page_num(book(), t->w);
    if (n >= 0) gtk_notebook_remove_page(book(), n);
    if (!gtk_notebook_get_n_pages(book())) destroy();
}

void TerminalWindow::close_tab(Tab *t)
{
    Str what = t->busy();
    if (what.empty()) { if (t->pid > 0) hangup(t); remove_tab(t); return; }
    alert(this, "Close this tab?", fmt("“%s” is still running in it and will be ended.", what), { .buttons = { "Cancel", "Close" } }, [me = Keep<TerminalWindow>(this), t = Keep<Tab>(t)](Str b) { if (b == "Close") { me->hangup(t); me->remove_tab(t); } });
}

/* What runs, and the size in characters, as on the Mac. */
void TerminalWindow::retitle()
{
    Tab *t = tab();
    if (!t) return;
    Str name = fmt("%s — %d×%d", label_text(t->title), vte_terminal_get_column_count(t->v), vte_terminal_get_row_count(t->v));
    const char *now = gtk_window_get_title(w);
    if (!now || name != now) title(name);
}

bool TerminalWindow::on_close()
{
    quit_pending = false;
    std::set<Str> busy;
    for (auto *t : tabs()) if (Str b = t->busy(); !b.empty()) busy.insert(b);
    if (busy.empty()) return false;
    quit_pending = true;
    alert(this, "Do you want to close this window?", "Closing it ends what is running: " + join(", ", Strs(busy.begin(), busy.end())), { .buttons = { "Cancel", "Close" } }, [me = Keep<TerminalWindow>(this)](Str b) {
        me->quit_pending = false;
        if (b == "Close") me->destroy();
    });
    return true;
}

/* The usual terminal shortcuts keep working beside the menu ones. */
bool TerminalWindow::keys(GdkEventKey *e)
{
    Str k = key_name(gdk_keyval_to_lower(e->keyval));
    guint m = e->state & gtk_accelerator_get_default_mod_mask();
    if (m == GDK_CONTROL_MASK && k == "Page_Up") { gtk_notebook_prev_page(book()); return true; }
    if (m == GDK_CONTROL_MASK && k == "Page_Down") { gtk_notebook_next_page(book()); return true; }
    if (m == GDK_SHIFT_MASK && k == "Insert") { act_paste(); return true; }
    return false;
}

void TerminalWindow::zoom(double k)
{
    VteTerminal *v = tab()->v;
    vte_terminal_set_font_scale(v, k ? MAX(.4, MIN(4, vte_terminal_get_font_scale(v) * k)) : 1); hints();
}

/* re.escape() */
static Str escaped(View s) { Str out; for (char c : s) { if (c && strchr("()[]{}?*+-|^$\\.&~# \t\n\r\v\f", c)) out += '\\'; out += c; } return out; }

void TerminalWindow::find()
{
    GtkWidget *e = mk(GTK_TYPE_SEARCH_ENTRY, { { "activates-default", true }, { "text", last } });
    alert(this, "Find in this window:", "Searches upwards from the newest line.", { .buttons = { "Cancel", "Find" }, .icon = "system-search", .extra = e }, [me = Keep<TerminalWindow>(this), e](Str b) {
        Str t = me->last = entry_text(e);
        Tab *now = me->tab();
        if (b != "Find" || t.empty() || !now) return;
        VteRegex *r = vte_regex_new_for_search(escaped(t).c_str(), -1, MULTILINE | CASELESS, nullptr);
        vte_terminal_search_set_regex(now->v, r, 0); vte_terminal_search_set_wrap_around(now->v, true);
        if (r) vte_regex_unref(r);
        me->find_previous();
    });
    gtk_widget_grab_focus(e);
}

/* ---- the program ---- */
int Terminal::command_line(GApplicationCommandLine *cl, const Strs &args)
{
    const char *here = g_application_command_line_get_cwd(cl);
    Strs a = args, argv;
    Str cwd = here ? here : "";
    bool new_ = false;
    auto pop = [&] { Str s = a.front(); a.erase(a.begin()); return s; };
    while (!a.empty()) {
        Str o = pop();
        if ((o == "-e" || o == "--command") && !a.empty()) {
            Strs q;
            for (auto &x : a) q.push_back(shell_quote(x));
            argv = { "/bin/sh", "-c", a.size() == 1 ? a[0] : join(" ", q) }; a.clear();
        } else if ((o == "-x" || o == "--execute" || o == "--") && !a.empty()) { argv = a; a.clear(); }
        else if ((o == "--cwd" || o == "--working-directory") && !a.empty()) { cwd = path_join(cwd.empty() ? "/" : cwd, expand_home(pop())); new_ = true; }
        else if (o.starts_with("--working-directory=")) { cwd = partition(o, "=").b; new_ = true; }
        else if (o == "--new-window") new_ = true;
    }
    auto *w = !argv.empty() || new_ || windows().empty() ? (new TerminalWindow(this, argv, cwd))->w : windows()[0];
    gtk_window_present_with_time(w, gtk_get_current_event_time());
    return 0;
}

void Terminal::fresh()
{
    auto *w = dynamic_cast<TerminalWindow *>(Win::of(active()));
    Tab *t = w ? w->tab() : nullptr;
    gtk_window_present_with_time((new TerminalWindow(this, {}, t ? t->cwd() : ""))->w, gtk_get_current_event_time());
}

void Terminal::act_preferences()
{
    if (prefs) { gtk_window_present(GTK_WINDOW(prefs)); return; }
    GtkWidget *w = prefs = mk(GTK_TYPE_WINDOW, { { "title", "Terminal Preferences" }, { "resizable", false } });
    gtk_application_add_window(app, GTK_WINDOW(w));
    GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 10 }, { "row-spacing", 10 } });
    int rows = 0;
    auto put = [&](const char *t, GtkWidget *x) { gtk_grid_attach(GTK_GRID(g), label(t, "", { .x = 1 }), 0, rows, 1, 1); gtk_grid_attach(GTK_GRID(g), x, 1, rows++, 1, 1); };
    GtkWidget *look = gtk_combo_box_text_new();
    for (auto &p : PALETTES) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(look), p.name, p.name);
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(look), "", "Custom");
    Str text = conf.text("terminal", "foreground"), back = conf.text("terminal", "background");
    const char *now = "";
    for (auto &p : PALETTES) if (!*now && text == p.text && back == p.back) now = p.name;
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(look), now);
    GtkWidget *font = mk(GTK_TYPE_FONT_BUTTON, { { "font", real_font(conf.text("terminal", "font")) } }); on(font, "font-set", [](GtkWidget *b) { conf.set("terminal", "font", take(gtk_font_chooser_get_font(GTK_FONT_CHOOSER(b)))); });
    gtk_font_chooser_set_filter_func(GTK_FONT_CHOOSER(font), [](const PangoFontFamily *f, const PangoFontFace *, gpointer) -> gboolean { return pango_font_family_is_monospace((PangoFontFamily *)f); }, nullptr, nullptr);
    GdkRGBA c = colour(text), d = colour(back);
    GtkWidget *fg = mk(GTK_TYPE_COLOR_BUTTON, { { "rgba", &c } }), *bg = mk(GTK_TYPE_COLOR_BUTTON, { { "rgba", &d } });
    for (auto &[b, k] : { std::pair{ fg, "foreground" }, std::pair{ bg, "background" } }) on(b, "color-set", [k, look](GtkWidget *b) {
        GdkRGBA c;
        gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(b), &c);
        conf.set("terminal", k, fmt("#%02x%02x%02x", (int)std::nearbyint(c.red * 255), (int)std::nearbyint(c.green * 255), (int)std::nearbyint(c.blue * 255))); gtk_combo_box_set_active_id(GTK_COMBO_BOX(look), "");
    });
    on(look, "changed", [fg, bg](GtkWidget *l) {
        const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(l));
        for (auto &p : PALETTES) if (!g_strcmp0(id, p.name)) {
            conf.set_many("terminal", { { "foreground", p.text }, { "background", p.back } });
            GdkRGBA c = colour(p.text), d = colour(p.back);
            gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(fg), &c); gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(bg), &d);
        }
    });
    GtkWidget *op = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 30, 100, 1); gtk_range_set_value(GTK_RANGE(op), conf.real("terminal", "opacity") * 100); gtk_scale_set_draw_value(GTK_SCALE(op), false);
    on(op, "value-changed", [](GtkWidget *x) { conf.set("terminal", "opacity", *to_real(fmt("%.2f", gtk_range_get_value(GTK_RANGE(x)) / 100))); });
    GtkWidget *cur = gtk_combo_box_text_new();
    for (auto &[k, t] : { std::pair{ "block", "Block" }, std::pair{ "beam", "Vertical Bar" }, std::pair{ "underline", "Underline" } }) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(cur), k, t);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(cur), conf.text("terminal", "cursor").c_str()); on(cur, "changed", [](GtkWidget *c) { conf.set("terminal", "cursor", gtk_combo_box_get_active_id(GTK_COMBO_BOX(c))); });
    auto spin = [](const char *k, double a, double b, double by = 1) {
        GtkWidget *x = gtk_spin_button_new_with_range(a, b, by); gtk_spin_button_set_value(GTK_SPIN_BUTTON(x), conf.whole("terminal", k));
        on(x, "value-changed", [k](GtkWidget *x) { conf.set("terminal", k, (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(x))); });
        return x;
    };
    GtkWidget *bell = mk(GTK_TYPE_CHECK_BUTTON, { { "label", "Audible bell" }, { "active", conf.flag("terminal", "bell") } }); on(bell, "toggled", [](GtkWidget *b) { conf.set("terminal", "bell", (bool)gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b))); });
    put("Color scheme:", look); put("Font:", font); put("Text color:", hbox({ fg, label("Background:"), bg })); put("Opacity:", op); put("Cursor:", cur);
    put("New windows:", hbox({ spin("columns", 20, 400), label("columns"), spin("rows", 4, 200), label("rows") }));
    put("Remember:", hbox({ spin("scrollback", 0, 1000000, 1000), label("lines") })); put("", bell);
    gtk_container_set_border_width(GTK_CONTAINER(g), 20); gtk_container_add(GTK_CONTAINER(w), g);
    on(w, "destroy", [this] { prefs = nullptr; }); on(w, "key-press-event", [](GtkWidget *x, GdkEventKey *e) { if (e->keyval != GDK_KEY_Escape) return false; gtk_widget_destroy(x); return true; });
    gtk_widget_show_all(w);
}

PROGRAM(Terminal)
