/* TextEdit: a plain text editor with syntax colours. */
#include "spelling.h"
#include "textcode.h"

#include <gtksourceview/gtksource.h>

struct TextEdit : DocApp {
    bool wrap = conf.flag("textedit", "wrap", true), line_numbers = conf.flag("textedit", "line_numbers");

    TextEdit()
    {
        ident = "org.cheetah.TextEdit"; name = "TextEdit"; icon = "cheetah-textedit"; blurb = "A simple editor for text, notes and code."; help_topic = "apps";
        filters = { { "Text Documents", { "text/*" } } };
        create_doc();
    }

    Items menus() override;
    void actions() override { DocApp::actions(); act("characters", [] { spawn({ "cheetah-characters" }); }); }
    void new_window() override;
    void open_files(const Strs &paths, const Strs &options = {}) override;
};

struct Doc : Window {
    static inline int count = 0;
    Str path, etag, enc = "utf-8", eol = "\n";
    std::optional<Str> font;
    Ref<GFileMonitor> monitor;
    Ref<GtkSourceBuffer> source;
    GtkTextBuffer *buf;
    GtkWidget *view, *finder, *f, *r, *found;
    Ref<GtkCssProvider> font_css;
    Ref<GtkSourceSearchSettings> settings;
    Ref<GtkSourceSearchContext> search;
    spelling::Checker *spell;
    int watch;

    Doc(TextEdit *app, const Str &path = "");
    void destroyed() override { conf.unwatch(watch); if (monitor) g_file_monitor_cancel(monitor); }
    bool prose(GtkTextIter *i);
    void look_up(GtkWidget *menu);
    void set_font();
    void update();

    bool blank() { return path.empty() && !gtk_text_buffer_get_modified(buf) && gtk_text_buffer_get_char_count(buf) == 0; }
    bool load(const Str &path);
    void adopt_path(const Str &path);
    void tell_document();
    void outside_change();
    void write(const Str &path, std::function<void()> then = nullptr, const char *etag = nullptr);
    void save(std::function<void()> then = nullptr);
    void save_as(std::function<void()> then = nullptr);
    void revert();
    bool on_close() override;

    Str text() { GtkTextIter a, b; gtk_text_buffer_get_bounds(buf, &a, &b); return take(gtk_text_buffer_get_text(buf, &a, &b, true)); }
    bool selection(GtkTextIter *a, GtkTextIter *b) { return gtk_text_buffer_get_selection_bounds(buf, a, b); }
    int line() { GtkTextIter i; gtk_text_buffer_get_iter_at_mark(buf, &i, gtk_text_buffer_get_insert(buf)); return gtk_text_iter_get_line(&i); }
    void convert(Str (*fn)(View));
    void statistics();

    GtkWidget *make_find();
    void count_found();
    void open_find();
    void end_find();
    void use_selection();
    void find(bool forward, bool step = true);
    void replace();
    void replace_all();
    void ask_line();
    void go_to(int line);

    void wrap(bool on);
    void line_numbers(bool on);
    void set_language(const Str &ident);
    Str font_name() { Str n = conf.text("textedit", "font"); return n.empty() ? conf.text("appearance", "mono_font") : n; }
    void choose_font();
    void size(int by);
    void print();
};

static Str capitals(View t)
{
    static const Re word("[^\\W\\d_][\\w'’]*");
    return word.sub(t, [](const Match &m) { return upper(cut(m[0], 0, 1)) + lower(cut(m[0], 1)); });
}

Doc::Doc(TextEdit *a, const Str &p) : Window(a, "Untitled", 640, 460)
{
    if (p.empty()) { count++; title(count == 1 ? Str("Untitled") : fmt("Untitled %d", count)); }
    source = own((GtkSourceBuffer *)make_(GTK_SOURCE_TYPE_BUFFER, { { "implicit-trailing-newline", false } })); buf = GTK_TEXT_BUFFER(source.p);
    gtk_source_buffer_set_style_scheme(source, gtk_source_style_scheme_manager_get_scheme(gtk_source_style_scheme_manager_get_default(), "tango"));
    view = mk(GTK_SOURCE_TYPE_VIEW, { { "buffer", buf }, { "left-margin", 6 }, { "right-margin", 6 }, { "top-margin", 5 }, { "bottom-margin", 5 }, { "auto-indent", true }, { "tab-width", 4 }, { "smart-home-end", GTK_SOURCE_SMART_HOME_END_BEFORE } });
    style(view, "document"); on(view, "populate-popup", [this](GtkWidget *, GtkWidget *m) { look_up(m); });
    font_css = own(gtk_css_provider_new());
    gtk_style_context_add_provider(gtk_widget_get_style_context(view), GTK_STYLE_PROVIDER(font_css.p), GTK_STYLE_PROVIDER_PRIORITY_USER);
    pack(box, make_find());
    pack(box, scrolled(view, { .corner = true }), true);
    set_font();

    act("save", [this] { save(); }); act("save-as", [this] { save_as(); }); act("revert", [this] { revert(); }); act("print", [this] { print(); });
    act("undo", [this] { gtk_source_buffer_undo(source); }); act("redo", [this] { gtk_source_buffer_redo(source); });
    act("delete", [this] { gtk_text_buffer_delete_selection(buf, true, true); });
    act("upper-case", [this] { convert(upper); }); act("lower-case", [this] { convert(lower); }); act("capitals", [this] { convert(capitals); });
    act("count", [this] { statistics(); });
    act("find", [this] { open_find(); }); act("find-next", [this] { if (!entry_text(f).empty()) find(true); else open_find(); }); act("find-previous", [this] { find(false); });
    act_flag("match-case", false, [this](bool on) { gtk_source_search_settings_set_case_sensitive(settings, on); });
    act("use-selection", [this] { use_selection(); }); act("go-to-line", [this] { ask_line(); });
    act_flag("wrap", a->wrap, [this](bool on) { wrap(on); }); act_flag("line-numbers", a->line_numbers, [this](bool on) { line_numbers(on); });
    act("font", [this] { choose_font(); }); act("bigger", [this] { size(1); }); act("smaller", [this] { size(-1); });
    wrap(conf.flag("textedit", "wrap", true)); line_numbers(conf.flag("textedit", "line_numbers"));
    act_text("language", "", [this](Str v) { set_language(v); });

    on(buf, "modified-changed", [this](GtkTextBuffer *b) { set_modified(gtk_text_buffer_get_modified(b)); });
    for (auto *s : { "notify::can-undo", "notify::can-redo", "notify::has-selection" }) on(buf, s, [this] { update(); });
    spell = spelling::install(this, view, "textedit", [this](GtkTextIter *i) { return prose(i); });
    spell->prepare = [this](GtkTextIter *i, GtkTextIter *j) { gtk_source_buffer_ensure_highlight(source, i, j); };
    watch = conf.watch([this] { set_font(); });
    on(w, "realize", [this] { tell_document(); });
    if (!p.empty()) load(p);
    update();
    show_all(); gtk_widget_hide(finder);
    gtk_widget_grab_focus(view);
}

/* Whether the text at i is worth a spelling check: in a program's source, only comments and strings are. */
bool Doc::prose(GtkTextIter *i)
{
    auto *l = gtk_source_buffer_get_language(source);
    if (!l) return true;
    auto has = [&](const char *c) { return gtk_source_buffer_iter_has_context_class(source, i, c); };
    return !g_strcmp0(gtk_source_language_get_section(l), "Markup") ? !has("no-spell-check") : has("comment") || has("string");
}

void Doc::look_up(GtkWidget *m)
{
    GtkTextIter a, b;
    Str t = selection(&a, &b) ? join(" ", words_of(take(gtk_text_buffer_get_text(buf, &a, &b, false)))) : "";
    if (int64_t n = length(t); !(0 < n && n < 50)) return;
    GtkWidget *i = mk(GTK_TYPE_MENU_ITEM, { { "label", fmt("Look Up “%s”", t) }, { "use-underline", false } });
    on(i, "activate", [t] { spawn({ "cheetah-dictionary", "--", t }); });
    gtk_menu_shell_prepend(GTK_MENU_SHELL(m), gtk_separator_menu_item_new()); gtk_menu_shell_prepend(GTK_MENU_SHELL(m), i); gtk_widget_show_all(m);
}

void Doc::set_font()
{
    Str name = font_name();
    if (font == name) return;
    font = name;
    PangoFontDescription *d = pango_font_description_from_string(name.c_str());
    const char *family = pango_font_description_get_family(d);
    Strs names;
    for (auto &x : split(family && *family ? family : "monospace", ",")) if (Str n = strip(x); !n.empty()) names.push_back("\"" + n + "\"");
    int size = pango_font_description_get_size(d);
    gtk_css_provider_load_from_data(font_css, fmt("textview { font-family: %s; font-size: %.1fpt; }", join(", ", names), size ? (double)size / PANGO_SCALE : 10.).c_str(), -1, nullptr);
    pango_font_description_free(d);
}

void Doc::update()
{
    enable("undo", gtk_source_buffer_can_undo(source)); enable("redo", gtk_source_buffer_can_redo(source));
    for (auto *n : { "cut", "copy", "delete", "upper-case", "lower-case", "capitals" }) enable(n, gtk_text_buffer_get_has_selection(buf));
    enable("revert", !path.empty());
}

/* ---- reading and writing ---- */
bool Doc::load(const Str &p)
{
    auto file = own(g_file_new_for_path(p.c_str()));
    char *bytes = nullptr, *tag = nullptr;
    gsize n = 0;
    Err e;
    Parent parent = gtk_widget_get_visible(widget()) ? Parent(this) : Parent(nullptr);
    if (!g_file_load_contents(file, nullptr, &bytes, &n, &tag, &e)) {
        if (e.is(G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) { adopt_path(p); return true; }         // a new file by that name
        alert(parent, fmt("“%s” could not be opened.", base_name(p)), e.text()); return false;
    }
    Str data(bytes, n), now = take(tag);
    g_free(bytes);
    if (View(data).substr(0, 8192).find('\0') != View::npos && !has_bom(data)) {
        alert(parent, fmt("“%s” is not a text document.", base_name(p)), "It contains data that TextEdit cannot show."); return false;
    }
    Decoded d = decode_text(data);
    enc = d.enc; eol = d.eol; etag = now;
    gtk_source_buffer_begin_not_undoable_action(source);
    gtk_text_buffer_set_text(buf, d.text.c_str(), -1);
    gtk_source_buffer_end_not_undoable_action(source);
    gtk_text_buffer_set_modified(buf, false);
    GtkTextIter top;
    gtk_text_buffer_get_start_iter(buf, &top); gtk_text_buffer_place_cursor(buf, &top);
    adopt_path(p);
    Str kind = take(g_content_type_guess(base_name(p).c_str(), (const guchar *)data.data(), MIN(data.size(), 2048), nullptr));
    auto *lang = gtk_source_language_manager_guess_language(gtk_source_language_manager_get_default(), base_name(p).c_str(), kind.c_str());
    gtk_source_buffer_set_highlight_syntax(source, length(d.text) < 3000000);                // colouring something this long takes the editor's breath away
    set_language(lang ? gtk_source_language_get_id(lang) : "");
    return true;
}

void Doc::adopt_path(const Str &given)
{
    Str p = given;                                                      // it may be our own path
    path = p;
    title(base_name(p));
    tell_document();
    static_cast<TextEdit *>(app)->remember(p);
    if (monitor) g_file_monitor_cancel(monitor);
    monitor = own(g_file_monitor_file(own(g_file_new_for_path(p.c_str())), G_FILE_MONITOR_NONE, nullptr, nullptr));
    if (monitor) on(monitor, "changed", [this](GFileMonitor *, GFile *, GFile *, int k) {
        if (k == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT || k == G_FILE_MONITOR_EVENT_CREATED) after(150, [me = Keep<Doc>(this)] { me->outside_change(); });
    });
    update();
}

/* On the window, for the session: it opens the document again at the next login. */
void Doc::tell_document()
{
    GdkWindow *g = gtk_widget_get_window(widget());
    if (!g || path.empty()) return;                                     // the realize handler calls again
    Str full = take(g_canonicalize_filename(path.c_str(), nullptr));
    gdk_property_change(g, gdk_atom_intern_static_string("_CHEETAH_DOCUMENT"), gdk_atom_intern_static_string("UTF8_STRING"), 8, GDK_PROP_MODE_REPLACE, (const guchar *)full.data(), (int)full.size());
}

/* Another program wrote the file. Follow it if nothing would be lost. */
void Doc::outside_change()
{
    if (gone || path.empty() || gtk_text_buffer_get_modified(buf)) return;
    auto info = own(g_file_query_info(own(g_file_new_for_path(path.c_str())), "etag::value", G_FILE_QUERY_INFO_NONE, nullptr, nullptr));
    if (!info) return;
    const char *tag = g_file_info_get_etag(info);
    if ((tag ? tag : "") != etag) { int at = line(); load(path); go_to(at); }
}

void Doc::write(const Str &given, std::function<void()> then, const char *tag)
{
    Str p = given, t = text();
    if (eol != "\n") t = swap_all(t, "\n", eol);
    auto data = encode_text(t, enc);
    if (!data) { enc = "utf-8"; data = t; }
    char *fresh = nullptr;
    Err e;
    if (!g_file_replace_contents(own(g_file_new_for_path(p.c_str())), data->data(), data->size(), tag, false, G_FILE_CREATE_NONE, &fresh, nullptr, &e)) {
        if (e.is(G_IO_ERROR, G_IO_ERROR_WRONG_ETAG))
            alert(this, fmt("The document “%s” has been changed by another application.", base_name(p)), "Saving replaces those changes with yours.", { .buttons = { "Cancel", "Save Anyway" }, .def = "Cancel" },
                  [me = Keep<Doc>(this), p, then](Str b) { if (b == "Save Anyway") me->write(p, then); });
        else alert(this, "The document could not be saved.", e.text());
        return;
    }
    etag = take(fresh);
    gtk_text_buffer_set_modified(buf, false);
    if (p != path) adopt_path(p);
    if (then) then();
}

void Doc::save(std::function<void()> then)
{
    if (path.empty()) { save_as(then); return; }
    Str tag = etag;
    write(path, then, or_null(tag));
}

void Doc::save_as(std::function<void()> then)
{
    const char *docs = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
    file_dialog(this, { .save = true, .folder = !path.empty() ? dir_name(path) : docs && *docs ? Str(docs) : home(), .name = !path.empty() ? base_name(path) : Str(gtk_window_get_title(w)) + ".txt" },
                [me = Keep<Doc>(this), then](Str p) { me->write(p, then); });
}

void Doc::revert()
{
    if (path.empty()) return;
    if (!gtk_text_buffer_get_modified(buf)) { load(path); return; }
    alert(this, fmt("Go back to the last saved version of “%s”?", gtk_window_get_title(w)), "Your changes will be lost.", { .buttons = { "Cancel", "Revert" }, .def = "Cancel" },
          [me = Keep<Doc>(this)](Str b) { if (b == "Revert") me->load(me->path); });
}

bool Doc::on_close()
{
    quit_pending = false;
    if (!gtk_text_buffer_get_modified(buf) || blank()) return false;
    quit_pending = true;
    present();
    alert(this, "Do you want to save changes to this document before closing?", "If you don't save, your changes will be lost.", { .buttons = { "Don't Save", "Cancel", "Save" } }, [me = Keep<Doc>(this)](Str b) {
        me->quit_pending = false;
        if (b == "Don't Save") me->destroy();
        else if (b == "Save") me->save([me] { me->destroy(); });
    });
    return true;
}

/* ---- editing ---- */
/* Puts the selected text through fn, and keeps it selected. */
void Doc::convert(Str (*fn)(View))
{
    GtkTextIter a, b;
    if (!selection(&a, &b)) return;
    int at = gtk_text_iter_get_offset(&a);
    Str t = take(gtk_text_iter_get_text(&a, &b)), fresh = fn(t);
    if (fresh == t) return;
    gtk_text_buffer_begin_user_action(buf); gtk_text_buffer_delete(buf, &a, &b); gtk_text_buffer_insert(buf, &a, fresh.data(), (int)fresh.size()); gtk_text_buffer_end_user_action(buf);
    gtk_text_buffer_get_iter_at_offset(buf, &a, at); gtk_text_buffer_get_iter_at_offset(buf, &b, at + (int)length(fresh));
    gtk_text_buffer_select_range(buf, &a, &b);
}

/* Lines, words and characters, of the selection if there is one. */
void Doc::statistics()
{
    GtkTextIter a, b;
    bool sel = selection(&a, &b);
    Str t = sel ? take(gtk_text_iter_get_text(&a, &b)) : text();
    auto words = words_of(t);
    const std::pair<const char *, int64_t> rows[] = { { "Lines", std::count(t.begin(), t.end(), '\n') + (!t.empty() && t.back() != '\n') }, { "Words", (int64_t)words.size() }, { "Characters", length(t) }, { "Without spaces", length(join("", words)) } };
    Strs lines;
    for (auto &r : rows) lines.push_back(fmt("%s: %s", r.first, grouped(r.second)));
    alert(this, sel ? Str("Statistics of the selection") : fmt("Statistics of “%s”", gtk_window_get_title(w)), join("\n", lines), { .icon = "cheetah-textedit" });
}

/* ---- find and replace ---- */
GtkWidget *Doc::make_find()
{
    settings = own((GtkSourceSearchSettings *)make_(GTK_SOURCE_TYPE_SEARCH_SETTINGS, { { "wrap-around", true } }));
    search = own((GtkSourceSearchContext *)make_(GTK_SOURCE_TYPE_SEARCH_CONTEXT, { { "buffer", buf }, { "settings", settings.p } }));
    on(search, "notify::occurrences-count", [this] { if (!gone) count_found(); });
    f = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Find" }, { "width-chars", 20 } }); r = mk(GTK_TYPE_ENTRY, { { "placeholder-text", "Replace with" }, { "width-chars", 18 } });
    on(f, "changed", [this] { gtk_source_search_settings_set_search_text(settings, or_null(entry_text(f))); find(true, false); }); on(f, "activate", [this] { find(true); });
    on(f, "stop-search", [this] { end_find(); });                        // the search field keeps Escape for itself
    on(r, "activate", [this] { replace(); });
    found = label("", "aqua-small", { .width = 14 });
    finder = hbox({ f, button("Previous", [this] { find(false); }), button("Next", [this] { find(true); }), found, nullptr, r, button("Replace", [this] { replace(); }), button("All", [this] { replace_all(); }) }, { .spacing = 6 });
    gtk_container_set_border_width(GTK_CONTAINER(finder), 5);
    on(finder, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { if (e->keyval != GDK_KEY_Escape) return false; end_find(); return true; });
    return finder;
}

void Doc::count_found()
{
    int n = gtk_source_search_context_get_occurrences_count(search);
    set_label(found, entry_text(f).empty() || n < 0 ? Str() : n == 0 ? Str("Not found") : fmt("%d found", n));
}

void Doc::open_find()
{
    gtk_widget_show(finder);
    GtkTextIter a, b;
    if (selection(&a, &b) && gtk_text_iter_get_line(&a) == gtk_text_iter_get_line(&b)) set_entry(f, take(gtk_text_iter_get_text(&a, &b)));
    gtk_source_search_context_set_highlight(search, true);
    gtk_widget_grab_focus(f);
}

void Doc::end_find() { gtk_widget_hide(finder); gtk_source_search_context_set_highlight(search, false); gtk_widget_grab_focus(view); }

void Doc::use_selection()
{
    GtkTextIter a, b;
    if (selection(&a, &b)) { set_entry(f, take(gtk_text_iter_get_text(&a, &b))); gtk_source_search_context_set_highlight(search, true); }
}

void Doc::find(bool forward, bool step)
{
    if (entry_text(f).empty()) return;
    GtkTextIter a, b, at, x, y;
    if (selection(&a, &b)) at = forward && step ? b : a;
    else gtk_text_buffer_get_iter_at_mark(buf, &at, gtk_text_buffer_get_insert(buf));
    if ((forward ? gtk_source_search_context_forward : gtk_source_search_context_backward)(search, &at, &x, &y, nullptr)) {
        gtk_text_buffer_select_range(buf, &x, &y); gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(view), gtk_text_buffer_get_insert(buf), .15, false, 0, 0);
    } else if (step) gtk_widget_error_bell(widget());
}

void Doc::replace()
{
    GtkTextIter a, b;
    Err e;
    if (selection(&a, &b) && !gtk_source_search_context_replace(search, &a, &b, entry_text(r).c_str(), -1, &e) && e) set_label(found, e.text());
    find(true);
}

void Doc::replace_all()
{
    Err e;
    guint n = gtk_source_search_context_replace_all(search, entry_text(r).c_str(), -1, &e);
    set_label(found, e ? e.text() : fmt("%d replaced", n));
}

void Doc::ask_line()
{
    int n = gtk_text_buffer_get_line_count(buf);
    GtkWidget *s = gtk_spin_button_new_with_range(1, n, 1); gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), line() + 1); gtk_entry_set_activates_default(GTK_ENTRY(s), true);
    alert(this, "Go to line:", fmt("This document has %d lines.", n), { .buttons = { "Cancel", "Go" }, .icon = "cheetah-textedit", .extra = s }, [me = Keep<Doc>(this), s](Str b) { if (b == "Go") me->go_to((int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(s)) - 1); });
    gtk_widget_grab_focus(s);
}

void Doc::go_to(int n)
{
    GtkTextIter i;
    gtk_text_buffer_get_iter_at_line(buf, &i, MAX(0, MIN(n, gtk_text_buffer_get_line_count(buf) - 1)));
    gtk_text_buffer_place_cursor(buf, &i);
    after(60, [me = Keep<Doc>(this)] { if (!me->gone) gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(me->view), gtk_text_buffer_get_insert(me->buf), 0, true, 0, .4); });
    gtk_widget_grab_focus(view);
}

/* ---- look ---- */
void Doc::wrap(bool on) { gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), on ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE); if (on != conf.flag("textedit", "wrap", true)) conf.set("textedit", "wrap", on); }
void Doc::line_numbers(bool on) { gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(view), on); if (on != conf.flag("textedit", "line_numbers")) conf.set("textedit", "line_numbers", on); }

void Doc::set_language(const Str &id)
{
    gtk_source_buffer_set_language(source, id.empty() ? nullptr : gtk_source_language_manager_get_language(gtk_source_language_manager_get_default(), id.c_str()));
    set_state("language", View(id));
    spell->again();
}

void Doc::choose_font()
{
    GtkWidget *d = mk(GTK_TYPE_FONT_CHOOSER_DIALOG, { { "title", "Fonts" }, { "transient-for", w }, { "modal", true }, { "font", real_font(font_name()) } });
    on(d, "response", [](GtkWidget *d, int r) {
        if (r == GTK_RESPONSE_OK) conf.set("textedit", "font", take(gtk_font_chooser_get_font(GTK_FONT_CHOOSER(d))));
        gtk_widget_destroy(d);
    });
    gtk_widget_show(d);
}

void Doc::size(int by)
{
    PangoFontDescription *d = pango_font_description_from_string(font_name().c_str());
    pango_font_description_set_size(d, std::clamp(pango_font_description_get_size(d) / PANGO_SCALE + by, 6, 72) * PANGO_SCALE);
    conf.set("textedit", "font", take(pango_font_description_to_string(d)));
    pango_font_description_free(d);
}

/* ---- printing ---- */
void Doc::print()
{
    auto c = own(gtk_source_print_compositor_new_from_view(GTK_SOURCE_VIEW(view)));
    const char *name = gtk_window_get_title(w);
    gtk_source_print_compositor_set_print_header(c, true); gtk_source_print_compositor_set_header_format(c, true, name, nullptr, "%N / %Q"); gtk_source_print_compositor_set_wrap_mode(c, GTK_WRAP_WORD_CHAR);
    for (auto *set : { gtk_source_print_compositor_set_top_margin, gtk_source_print_compositor_set_bottom_margin, gtk_source_print_compositor_set_left_margin, gtk_source_print_compositor_set_right_margin }) set(c, 15, GTK_UNIT_MM);
    auto op = own((GtkPrintOperation *)make_(GTK_TYPE_PRINT_OPERATION, { { "job-name", name }, { "embed-page-setup", true } }));
    on(op, "paginate", [c](GtkPrintOperation *o, GtkPrintContext *x) {
        if (!gtk_source_print_compositor_paginate(c, x)) return false;
        gtk_print_operation_set_n_pages(o, gtk_source_print_compositor_get_n_pages(c)); return true;
    });
    on(op, "draw-page", [c](GtkPrintOperation *, GtkPrintContext *x, int n) { gtk_source_print_compositor_draw_page(c, x, n); });
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(buf, &a, &b); gtk_text_buffer_remove_tag(buf, spell->tag, &a, &b);          // the marks are not for paper
    Keep<Doc> me(this);
    Err e;
    gtk_print_operation_run(op, GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG, w, &e);
    if (gone) return;
    if (e) alert(this, "The document could not be printed.", e.text());
    spell->again();
}

/* ---- the program ---- */
Items TextEdit::menus()
{
    auto *langs = gtk_source_language_manager_get_default();
    std::map<Str, Vec<std::pair<Str, Str>>> by;
    for (auto *i = gtk_source_language_manager_get_language_ids(langs); i && *i; i++) {
        auto *l = gtk_source_language_manager_get_language(langs, *i);
        if (!gtk_source_language_get_hidden(l)) by[gtk_source_language_get_section(l)].emplace_back(gtk_source_language_get_name(l), *i);
    }
    Items lang{ { "Plain Text", "win.language::" }, nullptr };
    for (auto &s : by) {
        std::stable_sort(s.second.begin(), s.second.end(), [](auto &a, auto &b) { return lower(a.first) < lower(b.first); });
        Items rows;
        for (auto &l : s.second) rows.push_back({ l.first, "win.language::" + l.second });
        lang.push_back({ s.first, rows });
    }
    return { file_menu({ { "Save", "win.save", "<Primary>s" }, { "Save As…", "win.save-as", "<Primary><Shift>s" }, { "Revert to Saved", "win.revert" }, nullptr, { "Print…", "win.print", "<Primary>p" } }),
             { EDIT.label, EDIT.sub + Items{ nullptr, { "Find", Items{ { "Find and Replace…", "win.find", "<Primary>f" }, { "Find Next", "win.find-next", "<Primary>g" }, { "Find Previous", "win.find-previous", "<Primary><Shift>g" }, { "Use Selection for Find", "win.use-selection", "<Primary>e" }, nullptr, { "Match Capitals", "win.match-case" } } },
                                             { "Go to Line…", "win.go-to-line", "<Primary>l" }, nullptr, spelling::menu(), { "Special Characters…", "app.characters" }, { "Transformations", Items{ { "Make Upper Case", "win.upper-case" }, { "Make Lower Case", "win.lower-case" }, { "Capitalize", "win.capitals" } } }, { "Statistics…", "win.count" } } },
             { "Format", Items{ { "Font…", "win.font", "<Primary>t" }, { "Bigger", "win.bigger", "<Primary>equal" }, { "Smaller", "win.smaller", "<Primary>minus" }, nullptr, { "Wrap to Window", "win.wrap" }, { "Line Numbers", "win.line-numbers" }, nullptr, { "Colors for", lang } } },
             WINDOW, HELP };
}

void TextEdit::new_window()
{
    auto *d = new Doc(this);
    takes_files(d->view, [this](Strs v) { open_files(v); });
    gtk_window_present_with_time(d->w, gtk_get_current_event_time());
}

void TextEdit::open_files(const Strs &paths, const Strs &options)
{
    std::optional<int64_t> line;
    for (auto &o : options) if (!line && all_digits(cut(o, 1))) line = to_int(cut(o, 1));
    for (auto &p : paths) {
        auto find = [&](auto good) -> Doc * { for (auto *w : own_windows()) if (auto *d = dynamic_cast<Doc *>(w); d && good(d)) return d; return nullptr; };
        Doc *d = find([&](Doc *d) { return !d->path.empty() && real_path(d->path) == real_path(p); });
        if (!d) {
            if ((d = find([](Doc *d) { return d->blank(); }))) d->load(p);
            else {
                if (is_dir(p)) continue;
                d = new Doc(this, p);
                takes_files(d->view, [this](Strs v) { open_files(v); });
                if (d->path.empty()) { d->destroy(); continue; }
            }
        }
        if (line && *line) d->go_to((int)MIN(*line - 1, INT_MAX));
        gtk_window_present_with_time(d->w, gtk_get_current_event_time());
    }
}

PROGRAM(TextEdit)
