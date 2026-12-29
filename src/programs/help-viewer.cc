/* Help Viewer: Cheetah's help, in a window of its own rather than a web browser.  As cheetah/apps/helpviewer.py.
 *
 * cheetah-help-viewer [TOPIC]      TOPIC is a section of the help, such as finder or dock */
#include "ui.h"

#include <dlfcn.h>
#include <webkit2/webkit2.h>

/* ---- WebKit, loaded when it is there: the package only recommends it ---- */
#define WEBKIT(F) F(webkit_user_content_manager_new) F(webkit_web_view_new_with_user_content_manager) F(webkit_web_view_get_settings) F(webkit_settings_set_enable_javascript) \
    F(webkit_settings_set_enable_developer_extras) F(webkit_settings_set_allow_file_access_from_file_urls) F(webkit_web_view_get_find_controller) F(webkit_user_content_manager_remove_all_style_sheets) \
    F(webkit_user_content_manager_add_style_sheet) F(webkit_user_style_sheet_new) F(webkit_user_style_sheet_unref) F(webkit_navigation_policy_decision_get_navigation_action) \
    F(webkit_navigation_action_get_request) F(webkit_uri_request_get_uri) F(webkit_policy_decision_ignore) F(webkit_web_view_load_uri) F(webkit_web_view_go_back) F(webkit_web_view_go_forward) \
    F(webkit_web_view_can_go_back) F(webkit_web_view_can_go_forward) F(webkit_web_view_get_title) F(webkit_web_view_execute_editing_command) F(webkit_web_view_set_zoom_level) \
    F(webkit_web_view_get_zoom_level) F(webkit_print_operation_new) F(webkit_print_operation_run_dialog) F(webkit_find_controller_search_finish) F(webkit_find_controller_search_previous) \
    F(webkit_find_controller_search_next) F(webkit_find_controller_search) F(webkit_find_controller_count_matches)
namespace wk {
#define DECLARE(f) static decltype(&::f) f;
WEBKIT(DECLARE)
static bool load()
{
    // WebKit's DMA-BUF renderer leaves the window blank with some graphics drivers, NVIDIA's among them.
    // A page of text gains nothing from it, so it is off unless the variable is already set.
    g_setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", false);
    void *h = dlopen("libwebkit2gtk-4.1.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!h) return false;
#define FIND(f) if (!(f = (decltype(f))dlsym(h, #f))) return false;
    WEBKIT(FIND)
    return true;
}
}

/* the page's own colours, turned for dark mode */
static const char *const NIGHT = R"(
:root { color-scheme: dark; }
::-webkit-scrollbar { background: #26272a; width: 14px; }
::-webkit-scrollbar-thumb { background: #5a5b60; border-radius: 7px; border: 3px solid #26272a; }
body { color: #e6e6e8 !important; background: repeating-linear-gradient(#303134 0 2px, #2a2b2e 2px 4px) !important; }
main { background: #1e1f21 !important; border-color: #47484c !important; box-shadow: 0 6px 22px #0008 !important; }
h2 { border-top-color: #3a3b3e !important; } td { border-bottom-color: #333437 !important; }
a { color: #8fbfff !important; }
kbd { color: #e6e6e8; background: linear-gradient(#55565a, #3e3f42) !important; border-color: #18181a !important; }
code { color: #f0f0f2; }
)";

static Str help_page(const Str &topic = "")
{
    Str uri = take(g_filename_to_uri(data_path("help/index.html").c_str(), nullptr, nullptr));
    if (topic.empty()) return uri;
    Str t;
    for (char c : lower(topic)) if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') t += c;
    return uri + "#" + t;
}
static void launch(const Str &uri) { g_app_info_launch_default_for_uri(uri.c_str(), nullptr, nullptr); }

struct Viewer;
struct Page {
    Viewer *win;
    GtkWidget *widget = nullptr;
    explicit Page(Viewer *w) : win(w) {}
    virtual ~Page() = default;
    virtual void look() {}
    virtual void go(const Str &uri) = 0;
    virtual void back() = 0;
    virtual void forward() = 0;
    virtual bool can_back() = 0;
    virtual bool can_forward() = 0;
    virtual Str title() { return "Cheetah Help"; }
    virtual void copy() = 0;
    virtual void select_all() = 0;
    virtual void zoom(double k) = 0;
    virtual void print() = 0;
    virtual void find(const Str &text, bool back = false) = 0;
};

struct Viewer : Window {
    BigButton b_back, b_fwd;
    GtkWidget *query, *note;
    std::unique_ptr<Page> doc;
    int watching = 0;
    explicit Viewer(App *app);
    void destroyed() override;
    void say(const Str &text) { set_label(note, text); }
    void update()
    {
        if (!doc) return;
        gtk_widget_set_sensitive(b_back.button, doc->can_back()); gtk_widget_set_sensitive(b_fwd.button, doc->can_forward());
        title(doc->title());
        enable("back", doc->can_back()); enable("forward", doc->can_forward());
    }
    void act_copy() override { doc->copy(); }
    void act_select_all() override { doc->select_all(); }
};

/* The help as the page itself, with WebKit. */
struct WebPage : Page {
    WebKitUserContentManager *content;
    WebKitWebView *view;
    WebKitFindController *found;
    std::optional<Str> last;
    explicit WebPage(Viewer *w) : Page(w)
    {
        content = wk::webkit_user_content_manager_new();
        widget = wk::webkit_web_view_new_with_user_content_manager(content);
        view = reinterpret_cast<WebKitWebView *>(widget);
        WebKitSettings *s = wk::webkit_web_view_get_settings(view);
        wk::webkit_settings_set_enable_javascript(s, false); wk::webkit_settings_set_enable_developer_extras(s, false); wk::webkit_settings_set_allow_file_access_from_file_urls(s, false);
        on(widget, "decide-policy", [this](GtkWidget *, WebKitPolicyDecision *d, WebKitPolicyDecisionType kind) { return decide(d, kind); });
        on(widget, "load-changed", [this] { win->update(); });
        on(widget, "notify::title", [this] { win->update(); });
        found = wk::webkit_web_view_get_find_controller(view);
        on(found, "counted-matches", [this](WebKitFindController *, guint n) { win->say(n ? fmt("%d found", (int)n) : "Not found"); });
        on(found, "failed-to-find-text", [this] { win->say("Not found"); });
        look();
    }
    void look() override                                    // pages of the help in the colours of the desktop
    {
        wk::webkit_user_content_manager_remove_all_style_sheets(content);
        Str style = dark() ? NIGHT : "";
        if (!pinstripes()) style += fmt("@media screen { body { background: %s !important; } }", dark() ? "#2d2e31" : "#f0f0f1");
        if (style.empty()) return;
        WebKitUserStyleSheet *s = wk::webkit_user_style_sheet_new(style.c_str(), WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_STYLE_LEVEL_USER, nullptr, nullptr);
        wk::webkit_user_content_manager_add_style_sheet(content, s); wk::webkit_user_style_sheet_unref(s);
    }
    bool decide(WebKitPolicyDecision *d, WebKitPolicyDecisionType kind)     // pages of the help stay here; anything else goes to the program for it
    {
        if (kind != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) return false;
        const char *u = wk::webkit_uri_request_get_uri(wk::webkit_navigation_action_get_request(wk::webkit_navigation_policy_decision_get_navigation_action(reinterpret_cast<WebKitNavigationPolicyDecision *>(d))));
        Str uri = u ? u : "", mine = help_page();
        if (uri.starts_with("file://") && partition(uri, "#").a == partition(mine, "#").a) return false;
        wk::webkit_policy_decision_ignore(d);
        launch(uri);
        return true;
    }
    void go(const Str &uri) override { wk::webkit_web_view_load_uri(view, uri.c_str()); }
    void back() override { wk::webkit_web_view_go_back(view); }
    void forward() override { wk::webkit_web_view_go_forward(view); }
    bool can_back() override { return wk::webkit_web_view_can_go_back(view); }
    bool can_forward() override { return wk::webkit_web_view_can_go_forward(view); }
    Str title() override { const char *t = wk::webkit_web_view_get_title(view); return t && *t ? t : "Cheetah Help"; }
    void copy() override { wk::webkit_web_view_execute_editing_command(view, WEBKIT_EDITING_COMMAND_COPY); }
    void select_all() override { wk::webkit_web_view_execute_editing_command(view, WEBKIT_EDITING_COMMAND_SELECT_ALL); }
    void zoom(double k) override { wk::webkit_web_view_set_zoom_level(view, k == 0 ? 1 : std::max(.5, std::min(3., wk::webkit_web_view_get_zoom_level(view) * k))); }
    void print() override { auto p = own(wk::webkit_print_operation_new(view)); wk::webkit_print_operation_run_dialog(p, win->w); }
    void find(const Str &text, bool back) override
    {
        if (text.empty()) { wk::webkit_find_controller_search_finish(found); win->say(""); return; }
        uint32_t o = WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE | WEBKIT_FIND_OPTIONS_WRAP_AROUND | (back ? WEBKIT_FIND_OPTIONS_BACKWARDS : 0);
        if (last == text) { if (back) wk::webkit_find_controller_search_previous(found); else wk::webkit_find_controller_search_next(found); }
        else { last = text; wk::webkit_find_controller_search(found, text.c_str(), o, 1000); wk::webkit_find_controller_count_matches(found, text.c_str(), o, 1000); }
    }
};

/* The help without WebKit: the same words, set in a text view.  Just enough HTML for the help page is read: headings, paragraphs,
 * two-column tables, keys, code and links within the page. */
struct Reader {
    struct Open { Str name; GtkTextTag *link; };
    GtkTextBuffer *buf;
    Vec<Open> tags;
    int skip = 0, cell = 0;
    bool nav = false;
    GtkTextIter end() const { GtkTextIter i; gtk_text_buffer_get_end_iter(buf, &i); return i; }
    void insert(const Str &s) { GtkTextIter i = end(); gtk_text_buffer_insert(buf, &i, s.data(), (int)s.size()); }
    void newline(int n = 1)
    {
        GtkTextIter i = end();
        int have = 0;
        while (have < n && gtk_text_iter_backward_char(&i) && gtk_text_iter_get_char(&i) == '\n') have++;
        if (gtk_text_buffer_get_char_count(buf)) insert(Str(n - have, '\n'));
    }
    static Str decoded(const Str &s)
    {
        if (!has(s, "&")) return s;
        return swap_all(swap_all(swap_all(swap_all(swap_all(s, "&lt;", "<"), "&gt;", ">"), "&quot;", "\""), "&nbsp;", "\u00a0"), "&amp;", "&");
    }
    void feed(const Str &html)
    {
        static Re TAG("<!--.*?-->|<(/?)([a-zA-Z][a-zA-Z0-9]*)((?:\"[^\"]*\"|'[^']*'|[^'\">])*)>|<![^>]*>", "s"), ATTR("([a-zA-Z-]+)\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s>]+))");
        size_t at = 0;
        for (auto &m : TAG.all(html)) {
            if ((size_t)m.start() > at) data(decoded(html.substr(at, m.start() - at)));
            at = m.end();
            if (m[2].empty()) continue;
            Str name = lower(m[2]);
            if (m[1] == "/") { closed(name); continue; }
            Str rest = m[3];
            std::map<Str, Str> a;
            for (auto &x : ATTR.all(rest)) a[lower(x[1])] = decoded(!x[2].empty() ? x[2] : !x[3].empty() ? x[3] : x[4]);
            opened(name, a);
            if (!rest.empty() && rest.back() == '/') closed(name);
        }
        if (at < html.size()) data(decoded(html.substr(at)));
    }
    void opened(const Str &tag, std::map<Str, Str> &a)
    {
        if (tag == "style" || tag == "script" || tag == "head" || tag == "title") { skip++; return; }
        if (a.count("id")) { GtkTextIter i = end(); gtk_text_buffer_create_mark(buf, ("id-" + a["id"]).c_str(), &i, true); }
        if (tag == "h1" || tag == "h2" || tag == "h3") { newline(2); tags.push_back({ tag, nullptr }); }
        else if (tag == "p" || tag == "table" || tag == "nav") { newline(2); nav = nav || tag == "nav"; }
        else if (tag == "tr") { newline(); cell = 0; }
        else if (tag == "td") {
            if (cell) insert("\t");
            if (++cell == 1) tags.push_back({ "cell", nullptr });
        } else if (tag == "br") insert("\n");
        else if (tag == "kbd" || tag == "code") tags.push_back({ tag, nullptr });
        else if (tag == "b" || tag == "strong") tags.push_back({ "bold", nullptr });
        else if (tag == "i" || tag == "em") tags.push_back({ "italic", nullptr });
        else if (tag == "a" && !a["href"].empty()) {
            GtkTextTag *t = gtk_text_buffer_create_tag(buf, nullptr, "foreground", dark() ? "#8fbfff" : "#1a5fc4", "underline", PANGO_UNDERLINE_NONE, nullptr);
            g_object_set_data_full(G_OBJECT(t), "href", g_strdup(a["href"].c_str()), g_free);
            tags.push_back({ "", t });
        }
    }
    void closed(const Str &tag)
    {
        if (tag == "style" || tag == "script" || tag == "head" || tag == "title") { skip--; return; }
        static const std::map<Str, Str> NAMES = { { "h1", "h1" }, { "h2", "h2" }, { "h3", "h3" }, { "kbd", "kbd" }, { "code", "code" }, { "b", "bold" }, { "strong", "bold" }, { "i", "italic" }, { "em", "italic" }, { "td", "cell" } };
        auto n = NAMES.find(tag);
        if (tag == "a" && !tags.empty() && tags.back().link) tags.pop_back();
        else if (n != NAMES.end()) for (auto i = tags.begin(); i != tags.end(); ++i) if (i->name == n->second) { tags.erase(i); break; }
        if (tag == "h1" || tag == "h2" || tag == "h3") newline();
        if (tag == "a" && nav) insert("\n");
        if (tag == "nav") nav = false;
    }
    void data(const Str &text)
    {
        if (skip) return;
        static Re SPACE("\\s+");
        Str d = SPACE.sub(text, " ");
        GtkTextIter e = end();
        if (strip(d).empty() && (!gtk_text_buffer_get_char_count(buf) || gtk_text_iter_starts_line(&e))) return;
        if (gtk_text_iter_starts_line(&e)) d = lstrip(d);
        if (d.empty()) return;
        int from = gtk_text_iter_get_offset(&e);
        insert(d);
        GtkTextIter a, b = end();
        gtk_text_buffer_get_iter_at_offset(buf, &a, from);
        for (auto &t : tags) { if (t.link) gtk_text_buffer_apply_tag(buf, t.link, &a, &b); else gtk_text_buffer_apply_tag_by_name(buf, t.name.c_str(), &a, &b); }
    }
};

struct TextPage : Page {
    Strs history;
    int at = -1, hit = -1;
    double scale = 1;
    std::optional<Str> last;
    GtkWidget *view;
    GtkTextBuffer *buf;
    explicit TextPage(Viewer *w) : Page(w)
    {
        view = mk(GTK_TYPE_TEXT_VIEW, { { "editable", false }, { "cursor-visible", false }, { "wrap-mode", GTK_WRAP_WORD }, { "left-margin", 36 }, { "right-margin", 36 }, { "top-margin", 24 }, { "bottom-margin", 36 }, { "pixels-below-lines", 2 } });
        buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
        auto tag = [this](const char *name, const char *first, auto... rest) { gtk_text_buffer_create_tag(buf, name, first, rest...); };
        tag("h1", "scale", 1.8, "weight", PANGO_WEIGHT_BOLD, nullptr); tag("h2", "scale", 1.3, "weight", PANGO_WEIGHT_BOLD, "pixels-above-lines", 10, nullptr);
        tag("h3", "weight", PANGO_WEIGHT_BOLD, "pixels-above-lines", 6, nullptr); tag("bold", "weight", PANGO_WEIGHT_BOLD, nullptr); tag("italic", "style", PANGO_STYLE_ITALIC, nullptr);
        tag("kbd", "family", "monospace", "scale", .9, "background", dark() ? "#55565a" : "#e6e6ea", nullptr); tag("code", "family", "monospace", nullptr);
        tag("cell", "weight", PANGO_WEIGHT_SEMIBOLD, nullptr); tag("found", "background", "#f5d76e", "foreground", "#000", nullptr);
        PangoTabArray *tabs = pango_tab_array_new_with_positions(1, true, PANGO_TAB_LEFT, 230);
        gtk_text_view_set_tabs(GTK_TEXT_VIEW(view), tabs); pango_tab_array_free(tabs);
        Reader r{ buf, {} };
        try { r.feed(read_file(data_path("help/index.html"))); } catch (const Trouble &e) { g_printerr("help: %s\n", e.what()); }
        on(view, "event-after", [this](GtkWidget *, GdkEvent *e) { clicked(e); });
        on(view, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { hover(e->x, e->y); return false; });
        widget = scrolled(view);
    }
    const char *link_at(double x, double y)
    {
        int bx, by;
        gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(view), GTK_TEXT_WINDOW_WIDGET, (int)x, (int)y, &bx, &by);
        GtkTextIter it;
        if (!gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(view), &it, bx, by)) return nullptr;
        GSList *tags = gtk_text_iter_get_tags(&it);
        const char *href = nullptr;
        for (GSList *l = tags; l && !href; l = l->next) href = (const char *)g_object_get_data(G_OBJECT(l->data), "href");
        g_slist_free(tags);
        return href;
    }
    void hover(double x, double y)
    {
        GdkWindow *g = gtk_text_view_get_window(GTK_TEXT_VIEW(view), GTK_TEXT_WINDOW_TEXT);
        auto c = own(gdk_cursor_new_from_name(gtk_widget_get_display(view), link_at(x, y) ? "pointer" : "text"));
        gdk_window_set_cursor(g, c);
    }
    void clicked(GdkEvent *e)
    {
        if (e->type != GDK_BUTTON_RELEASE || e->button.button != 1 || gtk_text_buffer_get_has_selection(buf)) return;
        if (const char *h = link_at(e->button.x, e->button.y)) go(*h == '#' ? help_page(h + 1) : Str(h));
    }
    void go(const Str &uri) override { show_at(uri, true); }
    void show_at(const Str &uri, bool record)
    {
        if (!uri.starts_with("file://")) { launch(uri); return; }
        Str frag = partition(uri, "#").b;
        GtkTextMark *m = frag.empty() ? nullptr : gtk_text_buffer_get_mark(buf, ("id-" + frag).c_str());
        GtkTextIter it;
        if (m) gtk_text_buffer_get_iter_at_mark(buf, &it, m); else gtk_text_buffer_get_start_iter(buf, &it);
        int offset = gtk_text_iter_get_offset(&it);
        idle([this, v = Ref<GtkWidget>(view), offset] {
            if (gtk_widget_get_parent(v)) { GtkTextIter i; gtk_text_buffer_get_iter_at_offset(buf, &i, offset); gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(v.p), &i, 0, true, 0, 0); }
        });
        if (record) { history.resize(at + 1); history.push_back(uri); at = (int)history.size() - 1; }
        win->update();
    }
    void back() override { if (can_back()) show_at(history[--at], false); }
    void forward() override { if (can_forward()) show_at(history[++at], false); }
    bool can_back() override { return at > 0; }
    bool can_forward() override { return at < (int)history.size() - 1; }
    void copy() override { gtk_text_buffer_copy_clipboard(buf, gtk_clipboard_get(GDK_SELECTION_CLIPBOARD)); }
    void select_all() override { GtkTextIter a, b; gtk_text_buffer_get_bounds(buf, &a, &b); gtk_text_buffer_select_range(buf, &a, &b); }
    void zoom(double k) override
    {
        scale = k == 0 ? 1 : std::max(.5, std::min(3., scale * k));
        PangoFontDescription *f = pango_font_description_from_string(fmt("Sans %.1f", 10 * scale).c_str());
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        gtk_widget_override_font(view, f);
        G_GNUC_END_IGNORE_DEPRECATIONS
        pango_font_description_free(f);
    }
    void print() override { win->say("Printing needs WebKit (the package gir1.2-webkit2-4.1)."); }
    void find(const Str &text, bool back) override
    {
        GtkTextIter a, b;
        gtk_text_buffer_get_bounds(buf, &a, &b);
        gtk_text_buffer_remove_tag_by_name(buf, "found", &a, &b);
        if (text.empty()) { win->say(""); return; }
        Vec<std::pair<int, int>> hits;
        GtkTextIter it = a, from, to;
        while (gtk_text_iter_forward_search(&it, text.c_str(), GTK_TEXT_SEARCH_CASE_INSENSITIVE, &from, &to, nullptr)) {
            hits.push_back({ gtk_text_iter_get_offset(&from), gtk_text_iter_get_offset(&to) });
            gtk_text_buffer_apply_tag_by_name(buf, "found", &from, &to); it = to;
        }
        if (hits.empty()) { win->say("Not found"); return; }
        int n = (int)hits.size(), k = last == text ? hit : -1;
        k = ((back ? k - 1 : k + 1) % n + n) % n;
        last = text; hit = k;
        gtk_text_buffer_get_iter_at_offset(buf, &from, hits[k].first); gtk_text_buffer_get_iter_at_offset(buf, &to, hits[k].second);
        gtk_text_buffer_select_range(buf, &from, &to); gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(view), &from, .1, false, 0, 0);
        win->say(fmt("%d of %d", k + 1, n));
    }
};

Viewer::Viewer(App *app) : Window(app, "Cheetah Help", 820, 640)
{
    act("back", [this] { doc->back(); }); act("forward", [this] { doc->forward(); }); act("contents", [this] { doc->go(help_page()); });
    act("find", [this] { gtk_widget_grab_focus(query); });
    act("find-next", [this] { doc->find(entry_text(query)); }); act("find-previous", [this] { doc->find(entry_text(query), true); });
    act("bigger", [this] { doc->zoom(1.15); }); act("smaller", [this] { doc->zoom(1 / 1.15); }); act("actual-size", [this] { doc->zoom(0); });
    act("print", [this] { doc->print(); });
    Toolbar *t = add_toolbar();
    b_back = t->tool("go-previous", "Back", [this] { doc->back(); });
    b_fwd = t->tool("go-next", "Forward", [this] { doc->forward(); });
    t->tool("go-home", "Contents", [this] { doc->go(help_page()); });
    t->space(true);
    query = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Search Help" }, { "width-chars", 20 }, { "valign", GTK_ALIGN_CENTER } });
    gtk_widget_set_margin_end(query, 8);
    on(query, "activate", [this] { doc->find(entry_text(query)); });
    on(query, "search-changed", [this] { doc->find(entry_text(query)); });
    on(query, "key-press-event", [this](GtkWidget *, GdkEventKey *e) {
        if (e->keyval != GDK_KEY_Return || !(e->state & GDK_SHIFT_MASK)) return false;
        doc->find(entry_text(query), true);
        return true;
    });
    t->add(query, nullptr, true);
    note = label("", "aqua-small", { .x = 1 }); gtk_widget_set_margin_end(note, 10);
    t->add(note, nullptr, true);
    static bool web = !g_getenv("CHEETAH_NO_WEBKIT") && wk::load();
    if (web) doc = std::make_unique<WebPage>(this); else doc = std::make_unique<TextPage>(this);
    pack(box, doc->widget, true);
    watching = conf.watch([this] { doc->look(); });
    show_all();
    update();
}

struct HelpViewer : App {
    Viewer *viewer = nullptr;
    HelpViewer()
    {
        ident = "org.cheetah.HelpViewer"; name = "Help Viewer"; icon = "cheetah-help-viewer"; blurb = "Cheetah's help.";
        create(G_APPLICATION_HANDLES_COMMAND_LINE);
    }
    Items menus() override
    {
        return { { "File", Items{ { "Print…", "win.print", "<Primary>p" }, nullptr, { "Close", "win.close", "<Primary>w" } } },
                 { "Edit", Items{ { "Copy", "win.copy", "<Primary>c" }, { "Select All", "win.select-all", "<Primary>a" }, nullptr,
                                  { "Find…", "win.find", "<Primary>f" }, { "Find Next", "win.find-next", "<Primary>g" }, { "Find Previous", "win.find-previous", "<Primary><Shift>g" } } },
                 { "View", Items{ { "Bigger Text", "win.bigger", "<Primary>plus" }, { "Smaller Text", "win.smaller", "<Primary>minus" }, { "Actual Size", "win.actual-size", "<Primary>0" } } },
                 { "Go", Items{ { "Back", "win.back", "<Alt>Left" }, { "Forward", "win.forward", "<Alt>Right" }, { "Contents", "win.contents", "<Alt>Home" } } },
                 WINDOW, HELP };
    }
    void act_help() override { topic(""); }
    void topic(const Str &t)
    {
        if (!viewer) viewer = new Viewer(this);
        viewer->doc->go(help_page(t));
        gtk_window_present_with_time(viewer->w, gtk_get_current_event_time());
    }
    int command_line(GApplicationCommandLine *, const Strs &args) override
    {
        Str t;
        for (auto &a : args) if (!a.starts_with("-")) { t = a; break; }
        topic(t);
        return 0;
    }
    void activate() override { topic(""); }
};

void Viewer::destroyed()
{
    conf.unwatch(watching);
    static_cast<HelpViewer *>(app)->viewer = nullptr;
}

PROGRAM(HelpViewer)
