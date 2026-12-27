/* Enchant looks the words up.  It is opened when it is there; without it there is simply no checking. */
#include "spelling.h"

#include <cstring>
#include <dlfcn.h>

namespace spelling {
static const int SLICE = 120;                               // lines looked at in one go
static const int LIMIT = 2000000;                           // characters; a longer text is a log, not a letter

struct Enchant {
    using Tell = void (*)(const char *, const char *, const char *, const char *, void *);
    void *(*broker_init)();
    void *(*request_dict)(void *, const char *);
    void (*list_dicts)(void *, Tell, void *);
    int (*check)(void *, const char *, ssize_t);
    char **(*suggest)(void *, const char *, ssize_t, size_t *);
    void (*free_list)(void *, char **);
    void (*add)(void *, const char *, ssize_t);
    void (*add_session)(void *, const char *, ssize_t);
    void *broker = nullptr;
    std::map<Str, void *> dicts;
    Enchant()
    {
        void *l = dlopen("libenchant-2.so.2", RTLD_NOW);
        if (!l) return;
        bool ok = true;
        auto get = [&](auto &f, const char *n) { f = (std::remove_reference_t<decltype(f)>)dlsym(l, n); ok &= f != nullptr; };
        get(broker_init, "enchant_broker_init"); get(request_dict, "enchant_broker_request_dict"); get(list_dicts, "enchant_broker_list_dicts"); get(check, "enchant_dict_check");
        get(suggest, "enchant_dict_suggest"); get(free_list, "enchant_dict_free_string_list"); get(add, "enchant_dict_add"); get(add_session, "enchant_dict_add_to_session");
        if (ok) broker = broker_init();
    }
    void *open(const Str &tag)
    {
        auto i = dicts.find(tag);
        if (i == dicts.end()) i = dicts.emplace(tag, broker && !tag.empty() ? request_dict(broker, tag.c_str()) : nullptr).first;
        return i->second;
    }
};
static Enchant &enchant() { static Enchant e; return e; }

Strs tags()
{
    static std::optional<Strs> known;
    if (!known) {
        std::set<Str> found;
        auto &e = enchant();
        if (e.broker) e.list_dicts(e.broker, [](const char *tag, const char *, const char *, const char *, void *d) { ((std::set<Str> *)d)->insert(tag); }, &found);
        static const Re plain("[a-z]{2,3}(_[A-Z]{2})?");
        known.emplace();
        for (auto &t : found) if (plain.full(t)) known->push_back(t);
    }
    return *known;
}

/* The dictionary to use: the one that was chosen, or the nearest to the user's language.  "" if there is none. */
Str pick(const Str &want, const Strs &have, const Strs &locales)
{
    if (has(have, want)) return want;
    for (auto &full : locales) {
        Str l = partition(partition(full, ".").a, "@").a;
        if (l == "C" || l == "POSIX" || l.empty()) continue;
        auto p = partition(l, "_");
        Strs near;
        for (auto &t : have) if (partition(t, "_").a == p.a) near.push_back(t);
        if (has(near, l)) return l;
        Str home = p.a == "en" && !p.b.empty() ? "en_GB" : p.a == "en" ? "en_US" : p.a == "pt" ? "pt_PT" : p.a == "zh" ? "zh_CN" : p.a + "_" + upper(p.a);
        if (near.empty()) continue;
        if (has(near, home)) return home;
        for (auto &t : near) if (has(t, "_")) return t;
        return near[0];
    }
    return "";
}

Str language()
{
    Strs l;
    for (auto *n = g_get_language_names(); *n; n++) l.push_back(*n);
    return pick(conf.text("spelling", "language"), tags(), l);
}

/* “English (United Kingdom)” for en_GB */
Str title(const Str &tag)
{
    static std::map<Str, Str> names;
    if (names.empty()) {
        names[""] = "";
        static const struct { const char *file, *key, *code; } from[] = { { "iso_639-2", "639-2", "alpha_2" }, { "iso_639-3", "639-3", "alpha_3" }, { "iso_3166-1", "3166-1", "alpha_2" } };
        for (auto &f : from) {
            Json j;
            try { j = Json::parse(read_file(fmt("/usr/share/iso-codes/json/%s.json", f.file))); } catch (const Trouble &) { continue; }
            for (auto &r : j[f.key].list) {
                Str c = r[f.code].text();
                if (c.empty()) continue;
                Str n = r["common_name"].text();
                names.emplace(c, n.empty() ? partition(r["name"].text(), ";").a : n);
            }
        }
    }
    auto name = [&](const Str &c) { auto i = names.find(c); return i == names.end() ? c : i->second; };
    auto p = partition(tag, "_");
    return name(p.a) + (p.b.empty() ? "" : " (" + name(p.b) + ")");
}

Words::Words(const Str &t) : tag(t), d(enchant().open(t)) {}

bool Words::right(const Str &word)
{
    Str w = swap_all(word, "’", "'");
    auto c = chars(w);
    bool up = false, low = false, later_up = false;
    for (size_t i = 0; i < c.size(); i++) {
        bool u = g_unichar_isupper(c[i]) || g_unichar_istitle(c[i]), l = g_unichar_islower(c[i]);
        up |= u; low |= l;
        if (i) later_up |= u;
    }
    if (c.size() < 2 || (up && !low) || later_up) return true;          // A, NATO, cheetahWM
       auto i = seen.find(w);
    if (i == seen.end()) i = seen.emplace(w, !d || enchant().check(d, w.data(), w.size()) <= 0).first;
    return i->second;
}

Strs Words::suggest(const Str &word, size_t most)
{
    Strs out;
    if (!d) return out;
    Str w = swap_all(word, "’", "'");
    size_t n = 0;
    char **v = enchant().suggest(d, w.data(), w.size(), &n);
    if (!v) return out;
    bool curly = has(word, "’");
    for (size_t k = 0; k < n && k < most; k++) out.push_back(curly ? swap_all(valid(v[k]), "'", "’") : valid(v[k]));
    enchant().free_list(d, v);
    return out;
}

void Words::accept(const Str &word, bool always)
{
    Str w = swap_all(word, "’", "'");
    if (d) (always ? enchant().add : enchant().add_session)(d, w.data(), w.size());
    seen.clear();
}

Words &words(const Str &tag)
{
    static std::map<Str, Words> all;
    return all.try_emplace(tag, tag).first->second;
}

/* start and end of every word in the text that is not in the dictionary */
Vec<std::pair<int, int>> mistakes(View text, const std::function<bool(const Str &)> &right)
{
    static const Re word("[\\p{L}\\p{Nl}\\p{No}]+(?:['’][\\p{L}\\p{Nl}\\p{No}]+)*"), chunk("\\S+");
    static const Re not_prose("://|@|^www\\.|[\\\\_\\d]|\\w/\\w|^[/~]|^\\.\\w|\\w\\.\\w");         // addresses, paths, file names, numbers with units
    Vec<std::pair<int, int>> out;
    GMatchInfo *m = nullptr;                                            // by hand: a long text is not copied for every word
    size_t seen = 0;
    int at = 0;                                                         // characters before the byte seen
    g_regex_match_full(chunk.r, text.data() ? text.data() : "", text.size(), 0, (GRegexMatchFlags)0, &m, nullptr);
    while (g_match_info_matches(m)) {
        int b, e;
        g_match_info_fetch_pos(m, 0, &b, &e);
        View c = text.substr(b, e - b);
        if (!not_prose.search(strip(c, ".,;:!?()[]{}\"'“”‘’«»…*"))) {
            at += (int)length(text.substr(seen, b - seen)); seen = b;
            for (auto &w : word.all(c)) if (!right(w[0])) { int from = at + (int)length(c.substr(0, w.start())); out.emplace_back(from, from + (int)length(w[0])); }
        }
        if (!g_match_info_next(m, nullptr)) break;
    }
    g_match_info_free(m);
    return out;
}

/* ---- the watcher of a view ---- */
static Vec<Checker *> all;

Checker::Checker(GtkWidget *v, const char *k, std::function<bool(GtkTextIter *)> r) : view(GTK_TEXT_VIEW(v)), buf(gtk_text_view_get_buffer(view)), key(k), reads(std::move(r))
{
    hold(); g_object_ref(buf);
    tag = gtk_text_buffer_create_tag(buf, nullptr, "underline", PANGO_UNDERLINE_ERROR, nullptr);
    GtkTextIter s;
    gtk_text_buffer_get_start_iter(buf, &s);
    a = gtk_text_buffer_create_mark(buf, nullptr, &s, true); b = gtk_text_buffer_create_mark(buf, nullptr, &s, false);
    Keep<Checker> me(this);                                             // the buffer may live longer than the view
    on(buf, "insert-text", [me](GtkTextBuffer *b, GtkTextIter *i, const char *t, int n) {
        GtkTextIter from;
        gtk_text_buffer_get_iter_at_offset(b, &from, gtk_text_iter_get_offset(i) - (int)length(View(t, n < 0 ? strlen(t) : (size_t)n)));
        if (!me->closed) me->touch(&from, i);
    }, true);
    on(buf, "delete-range", [me](GtkTextBuffer *, GtkTextIter *i) { if (!me->closed) me->touch(i, i); }, true);
    on(buf, "notify::cursor-position", [me] { if (!me->closed) me->moved(); });
    on(v, "button-press-event", [me](GtkTextView *w, GdkEventButton *e) {
        me->clicked = -1;
        if (e->button == 3) {
            int x, y;
            GtkTextIter i;
            gtk_text_view_window_to_buffer_coords(w, GTK_TEXT_WINDOW_TEXT, (int)e->x, (int)e->y, &x, &y);
            gtk_text_view_get_iter_at_location(w, &i, x, y); me->clicked = gtk_text_iter_get_offset(&i);
        }
        return false;
    });
    on(v, "populate-popup", [me](GtkTextView *, GtkWidget *menu) { me->popup(menu); }, true);     // after the view has put in its own
    on(v, "destroy", [me] { me->close(); });
    all.push_back(this);
    watching = conf.watch([this] { settings(); });
    settings();
}

void Checker::close()
{
    if (closed) return;
    closed = true;
    conf.unwatch(watching); std::erase(all, this);
    stop(timer); stop(idle_id);
    g_object_unref(buf); drop();
}

void Checker::settings()
{
    std::pair<bool, Str> now{ conf.flag("spelling", key.c_str()), language() };
    if (!state || *state != now) { state = now; again(); }
}

bool Checker::on_() const { return state->first && !state->second.empty() && gtk_text_buffer_get_char_count(buf) < LIMIT; }

/* Looks at the whole text anew. */
void Checker::again()
{
    GtkTextIter i, j;
    gtk_text_buffer_get_bounds(buf, &i, &j);
    gtk_text_buffer_remove_tag(buf, tag, &i, &j);
    dirty = false;
    if (on_()) { gtk_text_buffer_get_bounds(buf, &i, &j); touch(&i, &j); }
}

void Checker::touch(const GtkTextIter *i, const GtkTextIter *j)
{
    if (!on_()) return;
    if (!dirty) { gtk_text_buffer_move_mark(buf, a, i); gtk_text_buffer_move_mark(buf, b, j); dirty = true; }
    else {
        GtkTextIter x, y;
        gtk_text_buffer_get_iter_at_mark(buf, &x, a); gtk_text_buffer_get_iter_at_mark(buf, &y, b);
        if (gtk_text_iter_compare(i, &x) < 0) gtk_text_buffer_move_mark(buf, a, i);
        if (gtk_text_iter_compare(j, &y) > 0) gtk_text_buffer_move_mark(buf, b, j);
    }
    stop(timer);
    timer = after(250, [this] { timer = 0; if (!idle_id) idle_id = idle([this] { return step(); }, G_PRIORITY_LOW); });
}

/* Looks at the next lines, then lets the program breathe. */
bool Checker::step()
{
    if (!dirty || !on_()) { idle_id = 0; return false; }
    GtkTextIter i, j, end;
    gtk_text_buffer_get_iter_at_mark(buf, &i, a); gtk_text_buffer_get_iter_at_mark(buf, &end, b);
    gtk_text_iter_set_line_offset(&i, 0); j = i;
    gtk_text_iter_forward_lines(&j, SLICE);
    bool done = gtk_text_iter_compare(&j, &end) >= 0;
    if (done) { j = end; if (!gtk_text_iter_ends_line(&j)) gtk_text_iter_forward_to_line_end(&j); }
    mark(&i, &j);
    if (done) { dirty = false; idle_id = 0; return false; }
    gtk_text_buffer_move_mark(buf, a, &j);
    return true;
}

Vec<std::pair<GtkTextIter, GtkTextIter>> Checker::find(GtkTextIter i, GtkTextIter j)
{
    Vec<std::pair<GtkTextIter, GtkTextIter>> out;
    if (prepare) prepare(&i, &j);                                       // so that reads() can tell code from comments
    int base = gtk_text_iter_get_offset(&i);
    Str text = take(gtk_text_buffer_get_slice(buf, &i, &j, true));
    auto &w = words(language());
    for (auto &m : mistakes(text, [&](const Str &x) { return w.right(x); })) {
        GtkTextIter x, y;
        gtk_text_buffer_get_iter_at_offset(buf, &x, base + m.first);
        if (reads && !reads(&x)) continue;
        gtk_text_buffer_get_iter_at_offset(buf, &y, base + m.second);
        out.emplace_back(x, y);
    }
    return out;
}

void Checker::mark(const GtkTextIter *i, const GtkTextIter *j)
{
    gtk_text_buffer_remove_tag(buf, tag, i, j);
    int here = gtk_widget_has_focus(GTK_WIDGET(view)) ? get_int(buf, "cursor-position") : -1;
    for (auto &m : find(*i, *j)) {
        if (gtk_text_iter_get_offset(&m.second) == here) { skipped = gtk_text_buffer_create_mark(buf, nullptr, &m.first, true); continue; }
        gtk_text_buffer_apply_tag(buf, tag, &m.first, &m.second);
    }
}

void Checker::moved()
{
    GtkTextMark *m = skipped;
    skipped = nullptr;
    if (!m) return;
    GtkTextIter i;
    gtk_text_buffer_get_iter_at_mark(buf, &i, m); gtk_text_buffer_delete_mark(buf, m); touch(&i, &i);
}

bool Checker::next(GtkTextIter *x, GtkTextIter *y)
{
    GtkTextIter from, here, line, top, end;
    if (!gtk_text_buffer_get_selection_bounds(buf, &from, &here)) gtk_text_buffer_get_iter_at_mark(buf, &here, gtk_text_buffer_get_insert(buf));
    line = here; gtk_text_iter_set_line_offset(&line, 0);
    gtk_text_buffer_get_bounds(buf, &top, &end);
    const struct { GtkTextIter i, end; int after; } parts[] = { { line, end, gtk_text_iter_get_offset(&here) }, { top, here, 0 } };
    for (auto &p : parts) {
        GtkTextIter i = p.i;
        while (gtk_text_iter_compare(&i, &p.end) < 0) {
            GtkTextIter j = i;
            gtk_text_iter_forward_lines(&j, SLICE);
            for (auto &m : find(i, j)) {
                if (gtk_text_iter_get_offset(&m.first) < p.after) continue;
                *x = m.first; *y = m.second;
                gtk_text_buffer_select_range(buf, x, y); gtk_text_view_scroll_to_mark(view, gtk_text_buffer_get_insert(buf), .1, false, 0, 0);
                return true;
            }
            if (gtk_text_iter_compare(&j, &i) <= 0) break;
            i = j;
        }
    }
    return false;
}

/* The marked word around a place in the text. */
bool Checker::word_at(GtkTextIter i, GtkTextIter *x, GtkTextIter *y)
{
    if (!gtk_text_iter_has_tag(&i, tag)) {
        if (!gtk_text_iter_ends_tag(&i, tag)) return false;
        gtk_text_iter_backward_char(&i);
    }
    *x = *y = i;
    if (!gtk_text_iter_starts_tag(x, tag)) gtk_text_iter_backward_to_tag_toggle(x, tag);
    gtk_text_iter_forward_to_tag_toggle(y, tag);
    return true;
}

void Checker::popup(GtkWidget *menu)
{
    if (!GTK_IS_MENU(menu)) return;
    GtkTextIter at, end, x, y;
    if (clicked >= 0) gtk_text_buffer_get_iter_at_offset(buf, &at, clicked);
    else if (!gtk_text_buffer_get_selection_bounds(buf, &at, &end)) gtk_text_buffer_get_iter_at_mark(buf, &at, gtk_text_buffer_get_insert(buf));
    clicked = -1;
    if (!on_() || !word_at(at, &x, &y)) return;
    int from = gtk_text_iter_get_offset(&x), to = gtk_text_iter_get_offset(&y), n = 0;
    Str word = take(gtk_text_buffer_get_text(buf, &x, &y, true));
    auto line = [&] { gtk_menu_shell_insert(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new(), n++); };
    auto row = [&](const Str &text, std::function<void()> fn) {
        GtkWidget *m = mk(GTK_TYPE_MENU_ITEM, { { "label", text }, { "use-underline", false } });
        gtk_widget_set_sensitive(m, fn != nullptr);
        if (fn) on(m, "activate", [fn] { fn(); });
        gtk_menu_shell_insert(GTK_MENU_SHELL(menu), m, n++);
    };
    Strs guesses = words(language()).suggest(word);
    for (auto &s : guesses) row(s, [this, from, to, s] { replace(from, to, s); });
    if (guesses.empty()) row("No Guesses Found", nullptr);
    line();
    row("Ignore Spelling", [this, word] { accept(word, false); }); row("Learn Spelling", [this, word] { accept(word, true); });
    line();
    gtk_widget_show_all(menu);
}

void Checker::replace(int a, int b, const Str &fresh)
{
    GtkTextIter i, j;
    gtk_text_buffer_get_iter_at_offset(buf, &i, a); gtk_text_buffer_get_iter_at_offset(buf, &j, b);
    gtk_text_buffer_begin_user_action(buf); gtk_text_buffer_delete(buf, &i, &j); gtk_text_buffer_insert(buf, &i, fresh.data(), (int)fresh.size()); gtk_text_buffer_end_user_action(buf);
}

void Checker::accept(const Str &word, bool always)
{
    words(language()).accept(word, always);
    for (auto *c : Vec<Checker *>(all)) c->again();
}

Item menu()
{
    Items langs{ { "Automatic", "win.spell-language::" } };
    Vec<std::pair<Str, Str>> named;
    for (auto &t : tags()) named.emplace_back(title(t), t);
    std::stable_sort(named.begin(), named.end(), [](auto &a, auto &b) { return a.first < b.first; });
    if (!named.empty()) langs.push_back(nullptr);
    for (auto &n : named) langs.push_back({ n.first, "win.spell-language::" + n.second });
    return { "Spelling", Items{ { "Check Spelling", "win.check-spelling", "<Primary>semicolon" }, { "Check Spelling While Typing", "win.spell-typing" }, nullptr, { "Language", langs } } };
}

/* Gives a window the actions of menu(), and checks the text in view. */
Checker *install(Win *win, GtkWidget *view, const char *key, std::function<bool(GtkTextIter *)> reads)
{
    auto *c = new Checker(view, key, std::move(reads));
    auto follow = [win, key] { win->set_state("spell-typing", conf.flag("spelling", key)); win->set_state("spell-language", conf.text("spelling", "language")); };
    win->act_flag("spell-typing", conf.flag("spelling", key), [=](bool) { conf.set("spelling", key, !conf.flag("spelling", key)); follow(); c->settings(); });
    win->act_text("spell-language", conf.text("spelling", "language"), [=](Str v) { conf.set("spelling", "language", v); follow(); for (auto *k : Vec<Checker *>(all)) k->settings(); });
    win->act("check-spelling", [=] {
        GtkTextIter x, y;
        if (language().empty()) alert(win, "There is no spelling dictionary for your language.", "Install one with Debian’s package manager, for example hunspell-en-gb, then open this program again.");
        else if (!c->next(&x, &y)) alert(win, "No misspelt words were found.", "Language: " + title(language()), { .icon = "dialog-information" });
    });
    int id = conf.watch(follow);
    on(win->w, "destroy", [id] { conf.unwatch(id); });
    return c;
}
}
