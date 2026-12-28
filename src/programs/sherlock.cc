/* Sherlock: finds files by name, contents, kind, size and age, and searches the web.  As cheetah/apps/sherlock.py, whose search the menu bar still uses. */
#include "appdb.h"
#include "model.h"
#include "ui.h"

#include <dirent.h>
#include <fnmatch.h>
#include <sys/stat.h>
#include <atomic>
#include <deque>

static const std::map<Str, Strs> KINDS = { { "any", {} }, { "folder", {} }, { "document", { "text/", "application/pdf", "application/msword", "application/vnd.oasis", "application/vnd.openxml", "application/rtf" } }, { "picture", { "image/" } },
    { "music", { "audio/" } }, { "movie", { "video/" } }, { "archive", { "application/zip", "application/x-tar", "application/gzip", "application/x-7z", "application/vnd.rar", "application/x-compressed-tar", "application/x-xz", "application/x-bzip" } } };
struct Engine { const char *key, *name, *url; };
static const Engine ENGINES[] = { { "duckduckgo", "DuckDuckGo", "https://duckduckgo.com/?q=" }, { "wikipedia", "Wikipedia", "https://en.wikipedia.org/w/index.php?search=" }, { "debian", "Debian Packages", "https://packages.debian.org/search?keywords=" },
    { "google", "Google", "https://www.google.com/search?q=" } };
static const int LIMIT = 5000;

struct Query { Str name, text, where, kind = "any"; int days = 0; long long size = 0; bool hidden = false; };
struct Hit { Str path; bool folder; Str type; long long size, mtime; };

/* Walks folders in a thread and hands over results in small batches. */
struct Search {
    Query q;
    std::atomic<bool> stop{ false };
    std::function<void(Vec<Hit>)> got;                     // both called on the main loop
    std::function<void()> done;

    static void run(const std::shared_ptr<Search> &s)
    {
        thread([s] {
            Vec<Hit> batch;
            double last = monotonic();
            int n = 0;
            auto send = [&] { idle_([s, batch] { s->got(batch); return false; }); batch.clear(); };
            s->walk([&](Hit h) {
                batch.push_back(std::move(h)); n++;
                if (batch.size() >= 40 || monotonic() - last > .2) { send(); last = monotonic(); }
                return n < LIMIT && !s->stop;
            });
            if (!batch.empty()) send();
            idle_([s] { s->done(); return false; });
        });
    }
    void walk(const std::function<bool(Hit)> &found)
    {
        Str name = fold(q.name), text = q.text;
        for (char &c : text) if (c >= 'A' && c <= 'Z') c += 32;
        Strs words = words_of(name);
        bool wild = q.name.find_first_of("*?") != Str::npos;
        time_t since = time(nullptr) - q.days * 86400;
        const Strs &types = KINDS.at(q.kind);
        std::deque<Str> todo{ q.where };                    // level by level, so that what is near comes first
        while (!todo.empty() && !stop) {
            Str d = todo.front(); todo.pop_front();
            DIR *dir = opendir(d.c_str());
            if (!dir) continue;
            while (dirent *e = readdir(dir)) {
                if (stop) break;
                Str file = e->d_name;
                if (file == "." || file == ".." || (!q.hidden && file[0] == '.')) continue;
                Str path = path_join(d, file);
                struct stat st;
                if (lstat(path.c_str(), &st)) continue;
                bool folder = S_ISDIR(st.st_mode);
                if (folder && path != "/proc" && path != "/sys" && path != "/dev" && path != "/run") todo.push_back(path);
                Str low = fold(take(g_filename_display_name(file.c_str())));
                if (!words.empty()) {
                    if (wild) { if (fnmatch(name.c_str(), low.c_str(), FNM_NOESCAPE)) continue; }
                    else if (!std::all_of(words.begin(), words.end(), [&](const Str &w) { return has(low, w); })) continue;
                }
                if (!text.empty() && folder) continue;
                if (q.days && st.st_mtime < since) continue;
                if (q.size && (folder || !(q.size > 0 ? st.st_size >= q.size : st.st_size <= -q.size))) continue;
                if (q.kind == "folder" && !folder) continue;
                Str type = folder ? "inode/directory" : take(g_content_type_guess(file.c_str(), nullptr, 0, nullptr));
                if (!types.empty() && std::none_of(types.begin(), types.end(), [&](const Str &t) { return type.starts_with(t); })) continue;
                if (!text.empty() && !contains(path, st, text)) continue;
                if (!found({ path, folder, type, (long long)st.st_size, (long long)st.st_mtime })) { closedir(dir); return; }
            }
            closedir(dir);
        }
    }
    bool contains(const Str &path, const struct stat &st, const Str &text)
    {
        if (!(0 < st.st_size && st.st_size < (50 << 20)) || !S_ISREG(st.st_mode)) return false;
        FILE *f = fopen(path.c_str(), "rb");
        if (!f) return false;
        Str head(65536, 0), tail;
        head.resize(fread(head.data(), 1, head.size(), f));
        bool hit = false;
        if (head.find('\0') == Str::npos) while (!head.empty() && !stop) {                        // not text otherwise
            Str both = tail + head;
            for (char &c : both) if (c >= 'A' && c <= 'Z') c += 32;
            if (has(both, text)) { hit = true; break; }
            tail = head.substr(head.size() - std::min(head.size(), text.size()));
            head.resize(1 << 20);
            head.resize(fread(head.data(), 1, head.size(), f));
        }
        fclose(f);
        return hit;
    }
};

static GtkWidget *combo(const Vec<std::pair<Str, Str>> &rows)
{
    GtkWidget *c = gtk_combo_box_text_new();
    for (auto &[k, t] : rows) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), k.c_str(), t.c_str());
    return c;
}
static Str chosen(GtkWidget *c) { const char *s = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c)); return s ? s : ""; }

struct Sherlock_ : Window {
    std::shared_ptr<Search> search;
    GtkWidget *nb, *stack, *name_, *text, *where, *kind, *age, *size, *hidden, *btn, *more, *more_btn, *tree, *spin, *note, *show_btn, *open_btn, *query, *engine;
    Ref<GtkListStore> store;

    Sherlock_(App *app, const Strs &places) : Window(app, "Sherlock", 620, 480)
    {
        act("open", [this] { act_open(); }); act("reveal", [this] { act_reveal(); }); act("trash", [this] { act_trash(); });
        act("find", [this] { gtk_stack_set_visible_child_name(GTK_STACK(stack), "files"); gtk_widget_grab_focus(name_); });
        nb = gtk_stack_switcher_new(); gtk_widget_set_halign(nb, GTK_ALIGN_CENTER); stack = gtk_stack_new(); gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(nb), GTK_STACK(stack));
        gtk_stack_add_titled(GTK_STACK(stack), files(places), "files", "Files"); gtk_stack_add_titled(GTK_STACK(stack), web(), "web", "Internet");
        pack(box, vbox({ nb, X(stack) }, { .spacing = 8 }), true); gtk_widget_set_margin_top(nb, 10);
        show_all(); gtk_widget_hide(more); gtk_widget_grab_focus(name_); selected();
    }
    void destroyed() override { halt(); }

    /* ---- files ---- */
    GtkWidget *files(const Strs &places)
    {
        name_ = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "File name" }, { "hexpand", true } });
        text = mk(GTK_TYPE_ENTRY, { { "placeholder-text", "Any contents" }, { "hexpand", true } });
        for (GtkWidget *e : { name_, text }) on(e, "activate", [this] { go(); });
        Str mine = home();
        Vec<std::pair<Str, Str>> rows;
        for (auto &p : places) if (p != mine) { Str n = base_name(p); rows.push_back({ p, n.empty() ? p : n }); }
        rows.push_back({ mine, "Home" }); rows.push_back({ "/", "Whole Disk" });
        auto mon = own(g_volume_monitor_get());
        GList *mounts = g_volume_monitor_get_mounts(mon);
        for (GList *l = mounts; l; l = l->next) {
            auto root = own(g_mount_get_root((GMount *)l->data));
            if (char *p = g_file_get_path(root)) rows.push_back({ take(p), take(g_mount_get_name((GMount *)l->data)) });
        }
        g_list_free_full(mounts, g_object_unref);
        where = combo(rows); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(where), "?", "Other…"); gtk_combo_box_set_active(GTK_COMBO_BOX(where), 0);
        on(where, "changed", [this] { other(); });
        kind = combo({ { "any", "Any Kind" }, { "folder", "Folders" }, { "document", "Documents" }, { "picture", "Pictures" }, { "music", "Music" }, { "movie", "Movies" }, { "archive", "Archives" } });
        age = combo({ { "0", "Any Time" }, { "1", "Today" }, { "7", "Past Week" }, { "31", "Past Month" }, { "365", "Past Year" } });
        size = combo({ { "0", "Any Size" }, { "-1000", "Under 1 KB" }, { "1000000", "Over 1 MB" }, { "100000000", "Over 100 MB" }, { "1000000000", "Over 1 GB" } });
        hidden = gtk_check_button_new_with_label("Hidden files");
        for (GtkWidget *c : { kind, age, size }) gtk_combo_box_set_active(GTK_COMBO_BOX(c), 0);
        btn = button("Search", [this] { go(); }, true);
        more = hbox({ label("Containing:"), X(text), kind, age, size, hidden });
        more_btn = button("More Options", [this] {
            gtk_widget_set_visible(more, !gtk_widget_get_visible(more));
            gtk_button_set_label(GTK_BUTTON(more_btn), gtk_widget_get_visible(more) ? "Fewer Options" : "More Options");
        });
        store = own(gtk_list_store_new(8, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT, G_TYPE_DOUBLE));       // icon, name, folder, size, date, path, bytes, mtime
        tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store.p)); gtk_tree_view_set_enable_search(GTK_TREE_VIEW(tree), false);
        GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
        gtk_tree_selection_set_mode(sel, GTK_SELECTION_MULTIPLE);
        on(sel, "changed", [this] { selected(); });
        struct Col { const char *title; int col, sort, w; };
        for (auto [title_, col, sort, wide] : { Col{ "Name", 1, 1, 210 }, { "Folder", 2, 2, 200 }, { "Size", 3, 6, 74 }, { "Modified", 4, 7, 150 } }) {
            GtkTreeViewColumn *c = gtk_tree_view_column_new(); gtk_tree_view_column_set_title(c, title_);
            if (col == 1) {
                auto *p = gtk_cell_renderer_pixbuf_new(); g_object_set(p, "xpad", 3, nullptr);
                gtk_tree_view_column_pack_start(c, p, false); gtk_tree_view_column_add_attribute(c, p, "gicon", 0);
            }
            auto *r = gtk_cell_renderer_text_new(); g_object_set(r, "ellipsize", col < 3 ? PANGO_ELLIPSIZE_MIDDLE : PANGO_ELLIPSIZE_END, "xalign", col == 3 ? 1.0 : 0.0, nullptr);
            gtk_tree_view_column_pack_start(c, r, true); gtk_tree_view_column_add_attribute(c, r, "text", col);
            gtk_tree_view_column_set_sizing(c, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(c, wide); gtk_tree_view_column_set_resizable(c, true);
            gtk_tree_view_column_set_expand(c, col < 3); gtk_tree_view_column_set_sort_column_id(c, sort); gtk_tree_view_append_column(GTK_TREE_VIEW(tree), c);
        }
        on(tree, "row-activated", [this] { act_open(); });
        on(tree, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });
        GtkTargetEntry target = { (char *)"text/uri-list", 0, 0 };
        gtk_tree_view_enable_model_drag_source(GTK_TREE_VIEW(tree), GDK_BUTTON1_MASK, &target, 1, GDK_ACTION_COPY);
        on(tree, "drag-data-get", [this](GtkWidget *, GdkDragContext *, GtkSelectionData *d, guint, guint) {
            Strs uris;
            for (auto &p : paths()) uris.push_back(take(g_filename_to_uri(p.c_str(), nullptr, nullptr)));
            Vec<char *> v;
            for (auto &u : uris) v.push_back(u.data());
            v.push_back(nullptr);
            gtk_selection_data_set_uris(d, v.data());
        });
        spin = gtk_spinner_new(); note = label("", "aqua-small", { .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
        show_btn = button("Show in Finder", [this] { act_reveal(); }); open_btn = button("Open", [this] { act_open(); });
        GtkWidget *top = vbox({ hbox({ themed_icon("cheetah-sherlock", 40), X(name_), label("in"), where, btn }, { .spacing = 8 }), hbox({ more_btn, nullptr }), more }, { .spacing = 8, .margin = 12 });
        return vbox({ top, X(scrolled(tree)), hbox({ spin, X(note), show_btn, open_btn }, { .margin = 10 }) }, { .spacing = 0 });
    }
    void other()
    {
        if (chosen(where) != "?") return;
        gtk_combo_box_set_active(GTK_COMBO_BOX(where), 0);
        file_dialog(this, { .folders = true }, [c = Ref<GtkWidget>(where)](Str p) {
            Str n = base_name(p);
            gtk_combo_box_text_insert(GTK_COMBO_BOX_TEXT(c.p), 0, p.c_str(), (n.empty() ? p : n).c_str());
            gtk_combo_box_set_active(GTK_COMBO_BOX(c.p), 0);
        });
    }
    void go()
    {
        if (search && !search->stop) { halt(); finished(); return; }
        bool wide = gtk_widget_get_visible(more);
        Query q{ strip(entry_text(name_)), wide ? strip(entry_text(text)) : Str(), chosen(where), wide ? chosen(kind) : Str("any"), wide ? (int)to_int(chosen(age)).value_or(0) : 0,
                 wide ? (long long)to_int(chosen(size)).value_or(0) : 0, (bool)gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(hidden)) };
        if (q.name.empty() && q.text.empty() && q.kind == "any" && !q.days && !q.size) { gtk_widget_grab_focus(name_); return; }
        halt(); gtk_list_store_clear(store); gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(store.p), GTK_TREE_SORTABLE_UNSORTED_SORT_COLUMN_ID, GTK_SORT_ASCENDING);
        gtk_button_set_label(GTK_BUTTON(btn), "Stop"); gtk_spinner_start(GTK_SPINNER(spin)); set_label(note, "Searching…");
        auto s = std::make_shared<Search>();
        s->q = q;
        s->got = [me = Keep<Sherlock_>(this), raw = s.get()](Vec<Hit> rows) { if (!me->gone && me->search.get() == raw) me->found(rows); };
        s->done = [me = Keep<Sherlock_>(this), raw = s.get()] { if (!me->gone && me->search.get() == raw) me->finished(); };
        search = s;
        Search::run(s);
    }
    void halt() { if (search) search->stop = true; }
    int count() { return gtk_tree_model_iter_n_children(GTK_TREE_MODEL(store.p), nullptr); }
    void found(const Vec<Hit> &rows)
    {
        Str mine = home();
        for (auto &h : rows) {
            Str d = dir_name(h.path);
            if (d == mine || d.starts_with(mine + "/")) d = "~" + d.substr(mine.size());
            auto icon = own(g_content_type_get_icon(h.type.c_str()));
            gtk_list_store_insert_with_values(store, nullptr, -1, 0, icon.p, 1, take(g_filename_display_name(base_name(h.path).c_str())).c_str(), 2, d.c_str(), 3, (h.folder ? Str("--") : human_size((double)h.size)).c_str(),
                                              4, model::date_text(h.mtime).c_str(), 5, h.path.c_str(), 6, (int)std::min(h.size, 2147483647LL), 7, (double)h.mtime, -1);
        }
        set_label(note, fmt("%d found…", count()));
    }
    void finished()
    {
        search.reset();
        gtk_button_set_label(GTK_BUTTON(btn), "Search"); gtk_spinner_stop(GTK_SPINNER(spin));
        int n = count();
        set_label(note, !n ? Str("Nothing was found.") : fmt("%d item%s found%s", n, n == 1 ? "" : "s", n >= LIMIT ? fmt(" (the first %d)", LIMIT).c_str() : ""));
    }
    Strs paths()
    {
        Strs out;
        GtkTreeModel *m;
        GList *rows = gtk_tree_selection_get_selected_rows(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), &m);
        for (GList *l = rows; l; l = l->next) {
            GtkTreeIter i;
            char *p = nullptr;
            gtk_tree_model_get_iter(m, &i, (GtkTreePath *)l->data);
            gtk_tree_model_get(m, &i, 5, &p, -1);
            out.push_back(take(p));
        }
        g_list_free_full(rows, (GDestroyNotify)gtk_tree_path_free);
        return out;
    }
    void selected()
    {
        Strs p = paths();
        bool on_ = !p.empty();
        for (GtkWidget *b : { show_btn, open_btn }) gtk_widget_set_sensitive(b, on_);
        for (const char *n : { "open", "reveal", "trash" }) enable(n, on_);
        if (on_) set_label(note, p[0]);
    }
    void act_open()
    {
        Strs p = paths();
        if (p.size() > 20) p.resize(20);
        for (auto &x : p) {
            Str type = g_file_test(x.c_str(), G_FILE_TEST_IS_DIR) ? Str("inode/directory") : take(g_content_type_guess(x.c_str(), nullptr, 0, nullptr));
            if (GAppInfo *a = g_app_info_get_default_for_type(type.c_str(), false)) { appdb::launch(a, { x }); g_object_unref(a); }
            else spawn({ "cheetah-finder", "--reveal", x });
        }
    }
    void act_reveal()
    {
        Strs p = paths();
        if (p.empty()) return;
        if (p.size() > 20) p.resize(20);
        p.insert(p.begin(), { "cheetah-finder", "--reveal" });
        spawn(p);
    }
    void act_trash()
    {
        GtkTreeModel *m;
        GList *rows = gtk_tree_selection_get_selected_rows(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), &m);
        for (GList *l = g_list_last(rows); l; l = l->prev) {
            GtkTreeIter i;
            char *p = nullptr, *n = nullptr;
            gtk_tree_model_get_iter(m, &i, (GtkTreePath *)l->data);
            gtk_tree_model_get(m, &i, 1, &n, 5, &p, -1);
            Str path = take(p), name = take(n);
            auto f = own(g_file_new_for_path(path.c_str()));
            GError *e = nullptr;
            if (!g_file_trash(f, nullptr, &e)) { alert(this, "“" + name + "” could not be moved to the Trash.", e->message); g_error_free(e); break; }
            gtk_list_store_remove(store, &i);
        }
        g_list_free_full(rows, (GDestroyNotify)gtk_tree_path_free);
    }
    bool press(GdkEventButton *e)
    {
        if (e->button != 3) return false;
        GtkTreePath *p = nullptr;
        if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(tree), (int)e->x, (int)e->y, &p, nullptr, nullptr, nullptr)) return true;
        if (!gtk_tree_selection_path_is_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), p)) gtk_tree_view_set_cursor(GTK_TREE_VIEW(tree), p, nullptr, false);
        gtk_tree_path_free(p);
        popup(widget(), { { "Open", "win.open" }, { "Show in Finder", "win.reveal" }, nullptr, { "Move to Trash", "win.trash" } }, e);
        return true;
    }

    /* ---- the web ---- */
    GtkWidget *web()
    {
        query = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Search the Internet" }, { "hexpand", true } });
        on(query, "activate", [this] { surf(); });
        engine = gtk_combo_box_text_new();
        for (auto &e : ENGINES) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(engine), e.key, e.name);
        Str last = conf.text("sherlock", "engine");
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(engine), last.empty() ? "duckduckgo" : last.c_str());
        on(engine, "changed", [this] { conf.set("sherlock", "engine", chosen(engine)); });
        return vbox({ nullptr, themed_icon("internet-web-browser", 96), hbox({ X(query), engine, button("Search", [this] { surf(); }, true) }), label("The results open in your web browser.", "aqua-small", { .x = .5 }), nullptr }, { .spacing = 14, .margin = 30 });
    }
    void surf()
    {
        Str t = strip(entry_text(query)), id = chosen(engine);
        if (t.empty()) return;
        for (auto &e : ENGINES) if (id == e.key) {
            GError *err = nullptr;
            Str url = e.url + take(g_uri_escape_string(t.c_str(), nullptr, true));
            if (!gtk_show_uri_on_window(w, url.c_str(), gtk_get_current_event_time(), &err)) { alert(this, "The web browser could not be opened.", err->message); g_error_free(err); }
        }
    }
};

struct Sherlock : App {
    Sherlock()
    {
        ident = "org.cheetah.Sherlock"; name = "Sherlock"; icon = "cheetah-sherlock"; blurb = "Finds things."; help_topic = "apps";
        create(G_APPLICATION_HANDLES_COMMAND_LINE);
    }
    Items menus() override
    {
        return { { "File", Items{ { "New Search", "app.new", "<Primary>n" }, nullptr, { "Open", "win.open", "<Primary>o" }, { "Show in Finder", "win.reveal", "<Primary>r" }, { "Move to Trash", "win.trash", "<Primary>BackSpace" }, nullptr, { "Close", "win.close", "<Primary>w" } } },
                 { "Edit", Items{ { "Cut", "win.cut", "<Primary>x" }, { "Copy", "win.copy", "<Primary>c" }, { "Paste", "win.paste", "<Primary>v" }, { "Select All", "win.select-all", "<Primary>a" }, nullptr, { "Find", "win.find", "<Primary>f" } } },
                 WINDOW, HELP };
    }
    void startup() override { act("new", [this] { open({}); }); }
    void open(const Strs &places) { (new Sherlock_(this, places))->present(); }
    int command_line(GApplicationCommandLine *cl, const Strs &args) override
    {
        const char *cwd = g_application_command_line_get_cwd(cl);
        Strs a;
        bool fresh = has(args, "--new-window");
        for (auto &x : args) if (!x.starts_with("-")) a.push_back(path_join(cwd ? cwd : "/", x));
        if (!a.empty() || fresh || windows().empty()) {
            Strs folders;
            for (auto &x : a) if (g_file_test(x.c_str(), G_FILE_TEST_IS_DIR)) folders.push_back(x);
            open(folders);
        } else gtk_window_present(windows()[0]);
        return 0;
    }
};

PROGRAM(Sherlock)
