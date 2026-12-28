/* Expander: unpacks archives next to where they are, and shows what is in them.  As cheetah/apps/expander.py.
 *
 * cheetah-expander FILE…          expand
 * cheetah-expander --to DIR FILE…
 * cheetah-expander --show FILE…   show the contents */
#include "archives.h"
#include "ops.h"
#include "ui.h"

#include <dirent.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#include <atomic>
#include <deque>
#include <mutex>

static const Strs TAR = { ".tar", ".tar.gz", ".tgz", ".tar.bz2", ".tbz", ".tbz2", ".tar.xz", ".txz", ".tar.zst", ".tzst", ".tar.lz", ".tar.lzma", ".tar.z" };
static const std::pair<const char *, const char *> SINGLE[] = { { ".gz", "gzip" }, { ".bz2", "bzip2" }, { ".xz", "xz" }, { ".zst", "zstd" }, { ".lzma", "xz" }, { ".z", "gzip" } };

struct NeedsPassword {};

static bool ends_with_any(const Str &s, const Strs &ends) { return std::any_of(ends.begin(), ends.end(), [&](const Str &e) { return s.ends_with(e); }); }

static Str stem(const Str &path)                            // base_name() in the original: the name without what says it is packed
{
    Str n = base_name(path), low = lower(n);
    Strs ends = TAR;
    for (auto &[e, p] : SINGLE) ends.push_back(e);
    for (const char *e : { ".zip", ".7z", ".rar", ".deb", ".rpm", ".iso", ".cpio", ".jar", ".cab", ".arj", ".lzh" }) ends.push_back(e);
    std::stable_sort(ends.begin(), ends.end(), [](const Str &a, const Str &b) { return a.size() > b.size(); });
    for (auto &e : ends) if (low.ends_with(e) && n.size() > e.size()) return n.substr(0, n.size() - e.size());
    return n + " folder";
}

/* The program for this kind of archive, and the file its output goes to if it writes only one. */
static std::pair<Strs, Str> command(const Str &path, const Str &out, const std::optional<Str> &password)
{
    Str low = lower(path), pw = password.value_or(""), seven = archives::seven();
    auto have = [](const char *p) { return !which(p).empty(); };
    if (ends_with_any(low, TAR)) return { { "tar", "--no-same-owner", "-xf", path, "-C", out }, "" };
    for (auto &[e, prog] : SINGLE) if (low.ends_with(e)) {
        if (!have(prog)) throw Trouble(fmt("Install “%s” to open this kind of archive.", prog));
        return { { prog, "-dc", path }, path_join(out, stem(path)) };
    }
    if (low.ends_with(".deb")) return { { "dpkg-deb", "-R", path, out }, "" };
    if (ends_with_any(low, { ".zip", ".jar", ".cbz", ".epub", ".xpi", ".apk" }) && have("unzip") && !password && seven.empty()) return { { "unzip", "-q", "-o", path, "-d", out }, "" };
    if (ends_with_any(low, { ".rar", ".cbr" }) && have("unrar")) return { { "unrar", "x", "-idq", "-o+", "-p" + (pw.empty() ? Str("-") : pw), path, out + "/" }, "" };
    if (!seven.empty()) return { { seven, "x", "-y", "-bd", "-p" + pw, "-o" + out, path }, "" };
    if (low.ends_with(".zip")) {
        Strs a{ "unzip", "-q", "-o" };
        if (!pw.empty()) { a.push_back("-P"); a.push_back(pw); }
        for (const Str &x : { path, Str("-d"), out }) a.push_back(x);
        return { a, "" };
    }
    if (have("bsdtar")) return { { "bsdtar", "-xf", path, "-C", out }, "" };
    throw Trouble("Install the package “7zip” to open this kind of archive.");
}

struct Task {
    Str path, dest;
    std::optional<Str> password;
    std::atomic<bool> stopped{ false };
    std::mutex lock;
    pid_t pid = 0;                                          // of the program at work, which leads a group of its own
    int dropped = 0;
    std::function<void(Str, Str)> done;                     // (what was made, what went wrong), on the main loop

    void stop()
    {
        stopped = true;
        std::lock_guard l(lock);
        if (pid) killpg(pid, SIGTERM);
    }
    static void start(const std::shared_ptr<Task> &t)
    {
        thread([t] {
            Str res, err, out;
            try { res = t->expand(out); }
            catch (const NeedsPassword &) { err = "password"; }
            catch (const std::exception &e) { err = e.what(); }
            if (!out.empty() && g_file_test(out.c_str(), G_FILE_TEST_EXISTS)) remove_tree(out);
            idle_([t, res, err] { t->done(res, t->stopped ? Str() : err); return false; });
        });
    }
    Str expand(Str &out)
    {
        Str pattern = path_join(dest, ".expanding-XXXXXX");
        if (!mkdtemp(pattern.data())) throw Trouble(g_strerror(errno));
        out = pattern;
        auto [argv, single] = command(path, out, password);
        GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_PIPE);
        g_subprocess_launcher_set_stdout_file_path(l, single.empty() ? "/dev/null" : single.c_str());
        g_subprocess_launcher_set_child_setup(l, [](gpointer) { setsid(); }, nullptr, nullptr);
        g_subprocess_launcher_setenv(l, "LC_ALL", "C.UTF-8", true);
        Vec<const char *> v;
        for (auto &a : argv) v.push_back(a.c_str());
        v.push_back(nullptr);
        GError *e = nullptr;
        auto proc = own(g_subprocess_launcher_spawnv(l, v.data(), &e));
        g_object_unref(l);
        if (!proc) { Str why = e->message; g_error_free(e); throw Trouble(why); }
        { std::lock_guard g(lock); pid = (pid_t)*to_int(g_subprocess_get_identifier(proc)); if (stopped) killpg(pid, SIGTERM); }
        GBytes *said = nullptr;
        g_subprocess_communicate(proc, nullptr, nullptr, nullptr, &said, nullptr);
        { std::lock_guard g(lock); pid = 0; }
        Str err;
        if (said) { gsize n; const char *d = (const char *)g_bytes_get_data(said, &n); if (n) err = take(g_utf8_make_valid(d, (gssize)n)); g_bytes_unref(said); }
        if (stopped) return "";
        Str low = lower(err);
        if (has(low, "password") || has(low, "encrypted")) throw NeedsPassword();
        int status = g_subprocess_get_if_exited(proc) ? g_subprocess_get_exit_status(proc) : -1;
        if (status && !(argv[0].ends_with("unzip") && status == 1)) {
            Strs lines;
            for (auto &x : split(strip(err), "\n")) if (!strip(x).empty()) lines.push_back(x);
            if (lines.size() > 3) lines.erase(lines.begin(), lines.end() - 3);
            Str why = cut(join("\n", lines), 0, 400);
            throw Trouble(why.empty() ? "The archive is damaged or of an unknown kind." : why);
        }
        dropped = archives::drop_links(out);
        Strs top = list_dir(out);
        if (top.empty()) throw Trouble("The archive is empty.");
        bool one = top.size() == 1;                         // one thing inside: no need for another folder
        Str src = one ? path_join(out, top[0]) : out, name = one ? top[0] : stem(path);
        auto folder = own(g_file_new_for_path(dest.c_str()));
        auto made = ops::free_name(folder, name, false, g_file_test(src.c_str(), G_FILE_TEST_IS_DIR));
        Str final = take(g_file_get_path(made));
        if (src == out) chmod(out.c_str(), 0755);
        if (rename(src.c_str(), final.c_str())) throw Trouble(g_strerror(errno));
        return final;
    }
};

struct Expander;

struct Panel : Window {
    std::deque<std::pair<Str, Str>> queue;                  // the archive, and where to (or "")
    std::shared_ptr<Task> task;
    bool reveal = true, trash = false;
    GtkWidget *pic, *title_, *bar, *note, *stop_;
    explicit Panel(Expander *app);
    void destroyed() override;
    void add(const Strs &paths, const Str &dest) { for (auto &p : paths) if (g_file_test(p.c_str(), G_FILE_TEST_IS_REGULAR)) queue.push_back({ p, dest }); next(); }
    void next(const std::optional<Str> &password = std::nullopt)
    {
        if (task || queue.empty()) return;
        auto [path, dest] = queue.front();
        if (dest.empty()) dest = dir_name(abs_path(path));
        if (access(dest.c_str(), W_OK)) { const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD); dest = d ? Str(d) : home(); }
        set_label(title_, "Expanding “" + base_name(path) + "”");
        struct stat st;
        set_label(note, stat(path.c_str(), &st) ? Str() : human_size((double)st.st_size));
        gtk_widget_set_sensitive(stop_, true);
        auto t = std::make_shared<Task>();
        t->path = path; t->dest = dest; t->password = password;
        t->done = [me = Keep<Panel>(this), raw = t.get()](Str res, Str err) { if (!me->gone && me->task.get() == raw) me->finished(res, err); };
        task = t;
        Task::start(t);
        after(90, [me = Keep<Panel>(this), raw = t.get()] {
            if (me->gone || me->task.get() != raw) return false;
            gtk_progress_bar_pulse(GTK_PROGRESS_BAR(me->bar));
            return true;
        });
    }
    void halt()
    {
        if (queue.size() > 1) queue.resize(1);
        if (task) task->stop();
    }
    void finished(const Str &res, const Str &err);
    void skip() { queue.pop_front(); set_label(title_, "Drop an archive here to expand it."); set_label(note, ""); gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), 0); next(); }
};

/* What is in an archive, as a list that opens like folders; take out some or all of it. */
struct Contents : Window {
    Str path, password, tmp;
    std::shared_ptr<archives::Entries> entries = std::make_shared<archives::Entries>();
    BigButton b_sel, b_open;
    GtkWidget *find, *bar, *tree;
    Ref<GtkTreeStore> store;
    Ref<GtkTreeModel> filter, sorted;

    Contents(Expander *app, const Str &path);
    void destroyed() override;
    void read()
    {
        thread([me = Keep<Contents>(this), p = path, pw = password] {
            auto res = std::make_shared<archives::Entries>();
            Str err;
            try { *res = archives::list_entries(p, pw); }
            catch (const archives::NeedPassword &) { err = "password"; }
            catch (const std::exception &e) { err = e.what(); }
            idle_([me, res, err] { if (!me->gone) me->got(res, err); return false; });
        });
    }
    void got(const std::shared_ptr<archives::Entries> &res, const Str &err)
    {
        if (err == "password") { ask_password([this] { read(); }); return; }
        if (!err.empty()) { set_label(bar, "This archive could not be read."); alert(this, "“" + base_name(path) + "” could not be read.", err); return; }
        entries = res;
        std::map<Str, GtkTreeIter> nodes;
        Vec<const archives::Entry *> order;
        for (auto &e : *res) order.push_back(&e);
        std::stable_sort(order.begin(), order.end(), [](auto *a, auto *b) { return std::count(a->name.begin(), a->name.end(), '/') < std::count(b->name.begin(), b->name.end(), '/'); });
        for (auto *e : order) {
            size_t slash = e->name.rfind('/');
            auto parent = slash == Str::npos ? nodes.end() : nodes.find(e->name.substr(0, slash));
            Str base = slash == Str::npos ? e->name : e->name.substr(slash + 1);
            Str type = e->is_dir ? Str("inode/directory") : take(g_content_type_guess(base.c_str(), nullptr, 0, nullptr));
            char when[64] = "";
            if (e->mtime) { struct tm t = e->mtime->tm(); strftime(when, sizeof when, "%d %b %Y, %H:%M", &t); }
            auto icon = own(g_content_type_get_icon(type.c_str()));
            Str size = e->is_dir ? Str() : human_size((double)e->size), kind = e->is_dir ? Str("Folder") : take(g_content_type_get_description(type.c_str()));
            GtkTreeIter i;
            gtk_tree_store_insert_with_values(store, &i, parent == nodes.end() ? nullptr : &parent->second, -1, 0, icon.p, 1, base.c_str(), 2, size.c_str(), 3, when, 4, kind.c_str(), 5, e->name.c_str(), 6, (gboolean)e->is_dir,
                                              7, (double)(e->is_dir ? -1 : e->size), 8, e->mtime ? e->mtime->timestamp() : 0.0, -1);
            nodes[e->name] = i;
        }
        auto [n, total, locked] = archives::summary(*res);
        struct stat st;
        int64_t packed = stat(path.c_str(), &st) ? 0 : st.st_size;
        Str saved = total > packed && packed > 0 ? fmt(" — compressed to %s (%d%%)", human_size((double)packed).c_str(), (int)nearest(100.0 * packed / total)) : Str();
        set_label(bar, fmt("%d file%s, %s%s%s%s", (int)n, n == 1 ? "" : "s", human_size((double)total).c_str(), saved.c_str(), locked ? " — protected by a password" : "",
                           res->size() >= archives::LIMIT ? fmt(" — only the first %d items are shown", (int)archives::LIMIT).c_str() : ""));
        if (gtk_tree_model_iter_n_children(GTK_TREE_MODEL(store.p), nullptr) == 1) {
            GtkTreePath *p = gtk_tree_path_new_first();
            gtk_tree_view_expand_row(GTK_TREE_VIEW(tree), p, false);
            gtk_tree_path_free(p);
        }
    }
    void ask_password(std::function<void()> then)
    {
        GtkWidget *e = mk(GTK_TYPE_ENTRY, { { "visibility", false }, { "activates-default", true } });
        alert(this, "Enter the password for “" + base_name(path) + "”:", password.empty() ? "" : "That password was not right.", { .buttons = { "Cancel", "OK" }, .icon = "dialog-password", .extra = e },
              [this, e = Ref<GtkWidget>(e), then](Str b) { if (b == "OK") { password = entry_text(e); then(); } });
        gtk_widget_grab_focus(e);
    }
    static Str cell(GtkTreeModel *m, GtkTreeIter *i, int column) { char *s = nullptr; gtk_tree_model_get(m, i, column, &s, -1); return take(s); }
    static bool is_folder(GtkTreeModel *m, GtkTreeIter *i) { gboolean d; gtk_tree_model_get(m, i, 6, &d, -1); return d; }
    bool visible(GtkTreeModel *m, GtkTreeIter *i)
    {
        Str q = fold(strip(entry_text(find)));
        if (q.empty()) return true;
        Str name = fold(cell(m, i, 5));
        auto last = [](const Str &s) { size_t k = s.rfind('/'); return k == Str::npos ? s : s.substr(k + 1); };
        if (has(last(name), q)) return true;
        if (!is_folder(m, i)) return false;
        return std::any_of(entries->begin(), entries->end(), [&](const archives::Entry &e) { Str f = fold(e.name); return f.starts_with(name + "/") && has(last(f), q); });
    }
    Strs chosen()
    {
        Strs out;
        GtkTreeModel *m;
        GList *rows = gtk_tree_selection_get_selected_rows(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), &m);
        for (GList *l = rows; l; l = l->next) { GtkTreeIter i; gtk_tree_model_get_iter(m, &i, (GtkTreePath *)l->data); out.push_back(cell(m, &i, 5)); }
        g_list_free_full(rows, (GDestroyNotify)gtk_tree_path_free);
        return out;
    }
    void selection_changed()
    {
        Strs names = chosen();
        gtk_widget_set_sensitive(b_sel.button, !names.empty());
        bool one = false;
        if (names.size() == 1) for (auto &e : *entries) if (e.name == names[0]) { one = !e.is_dir; break; }
        gtk_widget_set_sensitive(b_open.button, one);
    }
    bool press(GdkEventButton *e)
    {
        if (e->button != 3) return false;
        GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
        GtkTreePath *p = nullptr;
        if (gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(tree), (int)e->x, (int)e->y, &p, nullptr, nullptr, nullptr)) {
            if (!gtk_tree_selection_path_is_selected(sel, p)) { gtk_tree_selection_unselect_all(sel); gtk_tree_selection_select_path(sel, p); }
            gtk_tree_path_free(p);
        }
        GtkWidget *m = gtk_menu_new();
        auto item = [m](const char *t, bool on_, std::function<void()> fn) {
            GtkWidget *i = gtk_menu_item_new_with_label(t);
            gtk_widget_set_sensitive(i, on_); on(i, "activate", [fn] { fn(); }); gtk_menu_shell_append(GTK_MENU_SHELL(m), i);
        };
        item("Open", gtk_widget_get_sensitive(b_open.button), [this] { open_item(); });
        item("Expand Selected To…", gtk_widget_get_sensitive(b_sel.button), [this] { expand_selected(); });
        item("Expand All", true, [this] { expand_all(); });
        gtk_widget_show_all(m); gtk_menu_attach_to_widget(GTK_MENU(m), tree, nullptr); gtk_menu_popup_at_pointer(GTK_MENU(m), (GdkEvent *)e);
        return true;
    }
    void expand_all();
    void activated(GtkTreePath *p)
    {
        GtkTreeModel *m = gtk_tree_view_get_model(GTK_TREE_VIEW(tree));
        GtkTreeIter i;
        if (!gtk_tree_model_get_iter(m, &i, p)) return;
        if (!is_folder(m, &i)) open_item();
        else if (gtk_tree_view_row_expanded(GTK_TREE_VIEW(tree), p)) gtk_tree_view_collapse_row(GTK_TREE_VIEW(tree), p);
        else gtk_tree_view_expand_row(GTK_TREE_VIEW(tree), p, false);
    }
    void take_out(const Strs &names, const Str &out, std::function<void(Str)> then)        // in the background
    {
        set_label(bar, fmt("Taking out %d item%s…", (int)names.size(), names.size() == 1 ? "" : "s"));
        thread([me = Keep<Contents>(this), p = path, pw = password, list = entries, names, out, then] {
            Str err;
            try { archives::extract(p, names, out, pw, list.get()); }
            catch (const archives::NeedPassword &) { err = "password"; }
            catch (const std::exception &e) { err = e.what(); }
            idle_([me, names, out, then, err] {
                if (me->gone) return false;
                if (err == "password") { me->ask_password([me, names, out, then] { me->take_out(names, out, then); }); return false; }
                auto [n, total, locked] = archives::summary(*me->entries);
                set_label(me->bar, fmt("%d file%s, %s", (int)n, n == 1 ? "" : "s", human_size((double)total).c_str()));
                then(err);
                return false;
            });
        });
    }
    Str scratch() { if (tmp.empty()) tmp = temp_dir("cheetah-archive-"); return tmp; }
    void open_item()
    {
        Strs names = chosen();
        if (names.size() != 1) return;
        Str pattern = path_join(scratch(), "XXXXXX");
        if (!mkdtemp(pattern.data())) return;
        take_out(names, pattern, [this, names, out = pattern](Str err) {
            if (!err.empty()) { alert(this, "“" + base_name(names[0]) + "” could not be taken out.", err); return; }
            Str p = path_join(out, names[0]);
            struct stat st;
            if (stat(p.c_str(), &st)) return;
            chmod(p.c_str(), st.st_mode & 07555);                       // a copy: changes to it would be lost
            GError *e = nullptr;
            if (!g_app_info_launch_default_for_uri(take(g_filename_to_uri(p.c_str(), nullptr, nullptr)).c_str(), nullptr, &e)) { alert(this, "There is no program to open “" + base_name(p) + "”.", e->message); g_error_free(e); }
        });
    }
    void expand_selected()
    {
        Strs names = chosen();
        if (names.empty()) return;
        file_dialog(this, { .title = "Expand To", .folder = dir_name(path), .folders = true }, [me = Keep<Contents>(this), names](Str folder) {
            if (me->gone) return;
            Str pattern = path_join(folder, ".expanding-XXXXXX");
            if (!mkdtemp(pattern.data())) { alert(me.p, "The items could not be taken out.", g_strerror(errno)); return; }
            me->take_out(names, pattern, [me, names, folder, out = pattern](Str err) {
                if (!err.empty()) { remove_tree(out); alert(me.p, "The items could not be taken out.", err); return; }
                auto into = own(g_file_new_for_path(folder.c_str()));
                Str last;
                for (auto &n : names) {
                    Str src = path_join(out, n);
                    struct stat st;
                    if (lstat(src.c_str(), &st)) continue;
                    Str dst = take(g_file_get_path(ops::free_name(into, base_name(n), false, g_file_test(src.c_str(), G_FILE_TEST_IS_DIR))));
                    if (!rename(src.c_str(), dst.c_str())) last = dst;
                }
                remove_tree(out);
                if (!last.empty()) spawn({ "cheetah-finder", "--reveal", last });
            });
        });
    }
    void drag_get(GtkSelectionData *data)                   // dragged out to the Finder: to a scratch folder, and those are handed over
    {
        Strs names = chosen();
        Str pattern = path_join(scratch(), "XXXXXX");
        if (!mkdtemp(pattern.data())) return;
        try { archives::extract(path, names, pattern, password, entries.get()); } catch (const std::exception &) { return; }
        Strs top, all;
        for (auto &n : names) {
            Str p = path_join(pattern, n);
            struct stat st;
            if (lstat(p.c_str(), &st)) continue;
            Str u = take(g_filename_to_uri(p.c_str(), nullptr, nullptr));
            all.push_back(u);
            if (!has(n, "/")) top.push_back(u);
        }
        Strs &use = top.empty() ? all : top;
        Vec<char *> v;
        for (auto &u : use) v.push_back(u.data());
        v.push_back(nullptr);
        gtk_selection_data_set_uris(data, v.data());
    }
};

static const Vec<Filter> ARCHIVES = { { "Archives", { "*.zip", "*.7z", "*.rar", "*.tar", "*.gz", "*.tgz", "*.bz2", "*.xz", "*.zst", "*.deb", "*.iso", "*.cab" } } };

struct Expander : DocApp {
    Panel *panel_ = nullptr;
    std::map<Str, Contents *> contents;
    bool once = false;
    Expander()
    {
        ident = "org.cheetah.Expander"; name = "Expander"; icon = "cheetah-expander"; blurb = "Opens ZIP, tar, 7z and other archives."; help_topic = "apps";
        filters = ARCHIVES;
        create_doc();
    }
    Items menus() override
    {
        return { { "File", Items{ { "Expand…", "app.open", "<Primary>o" }, { "Show Contents…", "app.show", "<Primary><Shift>o" }, nullptr, { "Close", "win.close", "<Primary>w" } } },
                 { "Options", Items{ { "Show in Finder When Done", "win.reveal" }, { "Move Archives to the Trash When Done", "win.trash" } } }, WINDOW, HELP };
    }
    void actions() override
    {
        DocApp::actions();
        act("show", [this] {
            Vec<Filter> f = filters;
            f.push_back({ "All Files", { "*" } });
            files_dialog(gtk_application_get_active_window(GTK_APPLICATION(app)), { .filters = f }, [this](Strs ps) { open_files(ps, { "--show" }); });
        });
    }
    Panel *panel() { if (!panel_) panel_ = new Panel(this); return panel_; }
    void new_window() override { panel()->present(); }
    void expand(const Strs &paths) { Panel *p = panel(); p->present(); p->add(paths, ""); }
    void open_files(const Strs &given, const Strs &options) override
    {
        Strs paths = given;
        if (has(options, "--show")) {
            if (paths.size() > 10) paths.resize(10);
            for (auto &p : paths) {
                if (!contents.count(p)) contents[p] = new Contents(this, p);
                gtk_window_present_with_time(contents[p]->w, gtk_get_current_event_time());
            }
            return;
        }
        if (windows().empty()) once = true;                 // opened by double-clicking: go away afterwards
        Str dest;
        if (has(options, "--to") && paths.size() > 1) { dest = paths[0]; paths.erase(paths.begin()); }
        Panel *p = panel(); p->present(); p->add(paths, dest);
    }
};

Panel::Panel(Expander *app) : Window(app, "Expander", 0, 0, false)
{
    act_flag("reveal", true, [this](bool on_) { reveal = on_; }); act_flag("trash", false, [this](bool on_) { trash = on_; });
    pic = themed_icon("cheetah-expander", 64);
    title_ = label("Drop an archive here to expand it.", "", { .ellipsize = 3 }); bar = gtk_progress_bar_new(); note = label("ZIP, tar, 7z, RAR, gzip and more", "aqua-small", { .ellipsize = 2 });
    stop_ = button("Stop", [this] { halt(); }); gtk_widget_set_sensitive(stop_, false);
    GtkWidget *v = vbox({ title_, bar, hbox({ X(note), stop_ }) }, { .spacing = 8 }); gtk_widget_set_valign(v, GTK_ALIGN_CENTER); gtk_widget_set_size_request(v, 330, -1);
    pack(box, hbox({ pic, X(v) }, { .spacing = 16, .margin = 18 }), true);
    takes_files(widget(), [this](Strs paths) { add(paths, ""); });
    show_all();
}

void Panel::destroyed() { halt(); static_cast<Expander *>(app)->panel_ = nullptr; }

void Panel::finished(const Str &res, const Str &err)
{
    auto done_task = task;
    task.reset();
    gtk_widget_set_sensitive(stop_, false); gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), 0);
    Str path = done_task->path;
    if (err == "password") {
        set_label(title_, "“" + base_name(path) + "” needs a password.");
        GtkWidget *e = mk(GTK_TYPE_ENTRY, { { "visibility", false }, { "activates-default", true } });
        bool again = done_task->password && !done_task->password->empty();
        alert(this, "Enter the password for “" + base_name(path) + "”:", again ? "That password was not right." : "", { .buttons = { "Cancel", "Expand" }, .icon = "dialog-password", .extra = e },
              [this, e = Ref<GtkWidget>(e)](Str b) { Str p = b == "Expand" ? entry_text(e) : Str(); if (!p.empty()) next(p); else skip(); });
        gtk_widget_grab_focus(e);
        return;
    }
    queue.pop_front();
    if (!err.empty()) {
        set_label(title_, "“" + base_name(path) + "” was not expanded."); set_label(note, "");
        alert(this, "“" + base_name(path) + "” could not be expanded.", err, {}, [this](Str) { next(); });
        return;
    }
    if (!res.empty()) {
        set_label(title_, "Expanded “" + base_name(path) + "”"); gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), 1);
        set_label(note, "Saved as “" + base_name(res) + "”" + (done_task->dropped ? fmt(" — %d unsafe links left out", done_task->dropped) : Str()));
        if (trash) { auto f = own(g_file_new_for_path(path.c_str())); g_file_trash(f, nullptr, nullptr); }
        if (reveal && queue.empty()) spawn({ "cheetah-finder", "--reveal", res });
    } else set_label(title_, "Stopped.");
    if (!queue.empty()) next();
    else if (static_cast<Expander *>(app)->once)
        after(1600, [me = Keep<Panel>(this)] { if (!me->gone && !me->task) gtk_widget_destroy(me->widget()); return false; });
}

Contents::Contents(Expander *app, const Str &path) : Window(app, base_name(path), 640, 460), path(path)
{
    Toolbar *t = add_toolbar();
    act("open-item", [this] { open_item(); }); act("expand-selected", [this] { expand_selected(); });
    t->tool("cheetah-expander", "Expand All", [this] { expand_all(); });
    b_sel = t->tool("folder-download", "Expand Selected", [this] { expand_selected(); });
    b_open = t->tool("document-open", "Open", [this] { open_item(); });
    t->space(true);
    find = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Search" }, { "width-chars", 18 }, { "valign", GTK_ALIGN_CENTER } });
    gtk_widget_set_margin_end(find, 8);
    on(find, "search-changed", [this] {
        gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(filter.p));
        if (!strip(entry_text(find)).empty()) gtk_tree_view_expand_all(GTK_TREE_VIEW(tree));
    });
    t->add(find, nullptr, true);
    bar = label("Reading “" + base_name(path) + "”…", "aqua-small", { .x = .5, .ellipsize = PANGO_ELLIPSIZE_MIDDLE }); style(bar, "finder-status");
    pack(box, bar);
    store = own(gtk_tree_store_new(9, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN, G_TYPE_DOUBLE, G_TYPE_DOUBLE));     // icon, name, size, date, kind, path inside, folder, bytes, time
    filter = own(gtk_tree_model_filter_new(GTK_TREE_MODEL(store.p), nullptr));
    gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(filter.p), [](GtkTreeModel *m, GtkTreeIter *i, gpointer d) -> gboolean { return ((Contents *)d)->visible(m, i); }, this, nullptr);
    sorted = own(gtk_tree_model_sort_new_with_model(filter));
    tree = gtk_tree_view_new_with_model(sorted);
    gtk_tree_view_set_enable_search(GTK_TREE_VIEW(tree), false); gtk_tree_view_set_rubber_banding(GTK_TREE_VIEW(tree), true);
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    gtk_tree_selection_set_mode(sel, GTK_SELECTION_MULTIPLE);
    GtkTreeViewColumn *c = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(c, "Name"); gtk_tree_view_column_set_expand(c, true); gtk_tree_view_column_set_resizable(c, true); gtk_tree_view_column_set_sort_column_id(c, 1);
    auto *ic = gtk_cell_renderer_pixbuf_new(); g_object_set(ic, "stock-size", GTK_ICON_SIZE_MENU, nullptr);
    gtk_tree_view_column_pack_start(c, ic, false); gtk_tree_view_column_add_attribute(c, ic, "gicon", 0);
    auto *tx = gtk_cell_renderer_text_new(); g_object_set(tx, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, nullptr);
    gtk_tree_view_column_pack_start(c, tx, true); gtk_tree_view_column_add_attribute(c, tx, "text", 1);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), c);
    struct Col { const char *title; int col, sort; };
    int n = 0;
    for (auto [head, col, by] : { Col{ "Size", 2, 7 }, { "Date Modified", 3, 8 }, { "Kind", 4, 4 } }) {
        auto *r = gtk_cell_renderer_text_new(); g_object_set(r, "xalign", n++ == 0 ? 1.0 : 0.0, nullptr);
        GtkTreeViewColumn *cc = gtk_tree_view_column_new_with_attributes(head, r, "text", col, nullptr);
        gtk_tree_view_column_set_resizable(cc, true); gtk_tree_view_column_set_sort_column_id(cc, by); gtk_tree_view_append_column(GTK_TREE_VIEW(tree), cc);
    }
    gtk_tree_sortable_set_default_sort_func(GTK_TREE_SORTABLE(sorted.p), [](GtkTreeModel *m, GtkTreeIter *a, GtkTreeIter *b, gpointer) {
        int d = (int)is_folder(m, b) - (int)is_folder(m, a);
        if (d) return d;
        Str x = fold(cell(m, a, 1)), y = fold(cell(m, b, 1));
        return (x > y) - (x < y);
    }, nullptr, nullptr);
    on(tree, "row-activated", [this](GtkTreeView *, GtkTreePath *p) { activated(p); });
    on(sel, "changed", [this] { selection_changed(); });
    on(tree, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });
    GtkTargetEntry target = { (char *)"text/uri-list", 0, 0 };
    gtk_drag_source_set(tree, GDK_BUTTON1_MASK, &target, 1, GDK_ACTION_COPY);
    on(tree, "drag-data-get", [this](GtkWidget *, GdkDragContext *, GtkSelectionData *d, guint, guint) { drag_get(d); });
    pack(box, scrolled(tree, { .corner = true }), true);
    selection_changed();
    show_all();
    read();
}

void Contents::destroyed()
{
    if (!tmp.empty()) remove_tree(tmp);
    static_cast<Expander *>(app)->contents.erase(path);
}

void Contents::expand_all() { static_cast<Expander *>(app)->expand({ path }); }

PROGRAM(Expander)
