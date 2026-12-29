/* Photos: the picture library, with albums and import from cameras, phones and cards. */
#include "images.h"
#include "photolib.h"

#include <list>
#include <sys/stat.h>

using photolib::File;
using photolib::Source;

static const char *KEYS = "application/x-cheetah-photos";
static bool phone(GFile *f) { Str s = take(g_file_get_uri_scheme(f)); return s == "gphoto2" || s == "mtp" || s == "afc"; }
static const int SMALLEST = 64, LARGEST = 256;
static const size_t KEPT = 600;                             // thumbnails held in memory

static Str counted(int64_t n, const char *word = "photo") { return fmt("%d %s%s", n, word, n == 1 ? "" : "s"); }
static Str count_text(const Strs &names)
{
    int64_t all = names.size(), movies = std::count_if(names.begin(), names.end(), photolib::is_movie);
    Strs parts;
    if (all > movies || !movies) parts.push_back(counted(all - movies));
    if (movies) parts.push_back(counted(movies, "movie"));
    return join(", ", parts);
}
static void failures(Win *parent, const char *text, const photolib::Failures &failed)
{
    if (failed.empty()) return;
    Strs lines;
    for (size_t n = 0; n < failed.size() && n < 8; n++) lines.push_back(failed[n].first + ": " + failed[n].second);
    alert(parent, text, join("\n", lines) + (failed.size() > 8 ? fmt("\nand %d more.", failed.size() - 8) : Str()));
}

/* work() off the main loop, then done(result, error) on it.  What goes wrong is reported, never silently lost. */
template <class W, class D> static void threaded(W work, D done)
{
    using R = std::invoke_result_t<W>;
    thread([work = std::move(work), done = std::move(done)] {
        auto r = std::make_shared<R>();
        std::optional<Str> error;
        try { *r = work(); } catch (const std::exception &e) { error = e.what(); }
        idle([r, error, done] { done(*r, error); });
    });
}

struct Seen : images::Thing {                               // what the thumbnailer wants to know about a file
    Seen(const Str &p, int64_t m, int64_t s) { path = p; mtime = m; size = s; uri = uri_of(p); ctype = take(g_content_type_get_mime_type(take(g_content_type_guess(p.c_str(), nullptr, 0, nullptr)).c_str())); }
};
struct Shot : Obj {                                         // one picture on a camera
    File file;
    Str name, uri;
    int64_t size, mtime;
    Shot(const File &f, GFileInfo *i) : file(f), name(g_file_info_get_name(i)), uri(take(g_file_get_uri(f))), size(g_file_info_get_size(i)), mtime(g_file_info_get_attribute_uint64(i, "time::modified")) {}
};
struct Device : Obj {
    Str id, name;
    const char *icon;
    File root;
    Ref<GMount> mount;
    Ref<GVolume> volume;
    Device(const Str &n, const File &r, const Ref<GMount> &m, const Ref<GVolume> &v) : id(take(g_file_get_uri(r))), name(n), root(r), mount(m), volume(v)
    {
        Str s = take(g_file_get_uri_scheme(r));
        icon = s == "mtp" || s == "afc" ? "phone" : s == "gphoto2" ? "camera-photo" : "media-flash";
    }
};

/* Cameras, phones and cards that are plugged in.  Without gvfs there simply are none. */
struct Devices : Obj {
    std::function<void()> changed;
    Vec<Keep<Device>> list;
    int generation = 0;
    Ref<GVolumeMonitor> monitor = own(g_volume_monitor_get());
    Vec<gulong> ids;

    explicit Devices(std::function<void()> f) : changed(std::move(f))
    {
        for (auto *s : { "mount-added", "mount-removed", "mount-changed", "volume-added", "volume-removed" }) ids.push_back(on(monitor.p, s, [this] { look(); }));
    }
    void close() { for (auto i : ids) g_signal_handler_disconnect(monitor, i); ids.clear(); generation++; changed = nullptr; }

    void look()
    {
        int mine = ++generation;
        Vec<Keep<Device>> mounts, volumes;
        GList *l = g_volume_monitor_get_mounts(monitor);
        for (GList *i = l; i; i = i->next) {
            auto m = own((GMount *)i->data);
            if (!g_mount_is_shadowed(m)) mounts.push_back(new Device(take(g_mount_get_name(m)), own(g_mount_get_root(m)), m, own(g_mount_get_volume(m))));
        }
        g_list_free(l);
        l = g_volume_monitor_get_volumes(monitor);
        for (GList *i = l; i; i = i->next) {
            auto v = own((GVolume *)i->data);
            auto root = own(g_volume_get_activation_root(v));
            if (!own(g_volume_get_mount(v)) && root && phone(root)) volumes.push_back(new Device(take(g_volume_get_name(v)), root, nullptr, v));
        }
        g_list_free(l);
        threaded([mounts] {                                 // a slow mount must not stop the window
            Vec<Keep<Device>> out;
            for (auto &d : mounts) if (phone(d->root) || (g_file_has_uri_scheme(d->root, "file") && g_file_query_file_type(own(g_file_get_child(d->root, "DCIM")), G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_DIRECTORY)) out.push_back(d);
            return out;
        }, [me = Keep<Devices>(this), mine, volumes](Vec<Keep<Device>> found, std::optional<Str>) {
            if (mine != me->generation) return;
            found.insert(found.end(), volumes.begin(), volumes.end());
            std::set<Str> seen;
            me->list.clear();
            for (auto &d : found) if (seen.insert(d->id).second) me->list.push_back(d);
            if (me->changed) me->changed();
        });
    }
};

struct Flag {                                               // as threading.Event; copies share it
    std::shared_ptr<std::atomic<bool>> f = std::make_shared<std::atomic<bool>>(false);
    void set() { *f = true; }
    void clear() { *f = false; }
    bool is_set() const { return *f; }
    operator photolib::Stopped() const { return [f = f] { return (bool)*f; }; }
};

struct Slideshow : Win {
    Vec<std::pair<Str, int>> pictures;
    size_t i;
    Ref<GdkPixbuf> pb;
    bool paused = false;
    guint timer = 0;
    int wanted = 0;
    GtkWidget *area = mk(GTK_TYPE_DRAWING_AREA);

    Slideshow(Window *parent, Vec<std::pair<Str, int>> p, size_t start) : pictures(std::move(p)), i(start)
    {
        adopt(GTK_WINDOW(mk(GTK_TYPE_WINDOW, { { "title", "Slideshow" }, { "transient-for", parent->w }, { "modal", true } })));
        on(area, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
        gtk_container_add(GTK_CONTAINER(w), area);
        gtk_widget_add_events(widget(), GDK_BUTTON_PRESS_MASK);
        on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return key(e->keyval); });
        on(w, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { if (e->button == 1) step(1); else gtk_widget_destroy(widget()); });
        gtk_window_set_default_size(w, 800, 600);
        gtk_window_fullscreen(w);
        gtk_widget_show_all(widget());
        load();
    }
    void destroyed() override { stop(timer); }
    void restart() { stop(timer); if (!paused) timer = after_s(4, [this] { timer = 0; step(1); }); }
    void step(int by) { i = (i + pictures.size() + by) % pictures.size(); load(); }

    void load()
    {
        stop(timer);
        int mine = ++wanted;
        auto [path, turn] = pictures[i];
        GdkScreen *screen = gtk_window_get_screen(w);
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        int limit = std::max(gdk_screen_get_width(screen), gdk_screen_get_height(screen));
        G_GNUC_END_IGNORE_DEPRECATIONS
        threaded([path = path, turn = turn, limit] {
            Err e;
            auto p = own(gdk_pixbuf_new_from_file_at_size(path.c_str(), limit, limit, &e));
            if (!p) e.raise();
            p = own(gdk_pixbuf_apply_embedded_orientation(p));
            return turn ? own(gdk_pixbuf_rotate_simple(p, (GdkPixbufRotation)((360 - turn) % 360))) : p;
        }, [me = Keep<Slideshow>(this), mine](Ref<GdkPixbuf> p, std::optional<Str>) {
            if (mine != me->wanted || me->gone || !gtk_widget_get_window(me->widget())) return;
            me->pb = p;
            gtk_widget_queue_draw(me->area);
            me->restart();
        });
    }

    void draw(cairo_t *cr)
    {
        int width = gtk_widget_get_allocated_width(area), height = gtk_widget_get_allocated_height(area);
        cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr);
        if (pb) {
            int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb);
            double f = std::min((double)width / pw, (double)height / ph);
            cairo_save(cr);
            cairo_translate(cr, (width - pw * f) / 2, (height - ph * f) / 2); cairo_scale(cr, f, f);
            gdk_cairo_set_source_pixbuf(cr, pb, 0, 0); cairo_paint(cr);
            cairo_restore(cr);
        }
        const char *text = paused ? "Paused" : pb ? nullptr : "This picture cannot be shown.";
        if (text) {
            cairo_text_extents_t e;
            cairo_set_source_rgba(cr, 1, 1, 1, .85); cairo_set_font_size(cr, 18); cairo_text_extents(cr, text, &e);
            cairo_move_to(cr, (width - e.width) / 2, height - 30); cairo_show_text(cr, text);
        }
    }

    bool key(guint k)
    {
        switch (k) {
        case GDK_KEY_Escape: case GDK_KEY_q: gtk_widget_destroy(widget()); return true;
        case GDK_KEY_Right: case GDK_KEY_Down: case GDK_KEY_Page_Down: step(1); return true;
        case GDK_KEY_Left: case GDK_KEY_Up: case GDK_KEY_Page_Up: step(-1); return true;
        case GDK_KEY_space: paused = !paused; restart(); gtk_widget_queue_draw(area); return true;
        default: return false;
        }
    }
};

struct Photos;
struct PhotosApp : App {
    Photos *win = nullptr;
    std::shared_ptr<photolib::Library> lib;
    File wanted;
    Ref<GMenu> album_menu = own(g_menu_new());

    PhotosApp() { ident = "org.cheetah.Photos"; name = "Photos"; icon = "cheetah-photos"; blurb = "Your pictures, in albums."; help_topic = "apps"; create(G_APPLICATION_HANDLES_COMMAND_LINE); }
    Items menus() override
    {
        return { { "File", Items{ { "Import…", "win.import", "<Primary>i" }, { "Export Originals…", "win.export", "<Primary>e" }, { "Show in Finder", "win.reveal" }, nullptr, { "Close", "win.close", "<Primary>w" } } },
                 { "Edit", Items{ { "Select All", "win.select-all", "<Primary>a" }, nullptr, { "Find", "win.find", "<Primary>f" } } },
                 { "Photo", Items{ { "Open", "win.open", "<Primary>o" }, { "Favourite", "win.favourite", "<Primary>d" }, nullptr, { "Rotate Left", "win.rotate-left", "<Primary>l" }, { "Rotate Right", "win.rotate-right", "<Primary>r" }, nullptr, { "Move to Trash", "win.trash" } } },
                 { "Album", Items{ { "New Album…", "win.new-album", "<Primary>n" }, { "Add to Album", G_MENU_MODEL(album_menu.p) }, { "Remove from Album", "win.remove-from-album" }, nullptr, { "Rename Album…", "win.rename-album" }, { "Delete Album…", "win.delete-album" } } },
                 { "View", Items{ { "Sort by", Items{ { "Date Taken", "win.sort::taken" }, { "Name", "win.sort::name" }, { "Date Added", "win.sort::added" } } }, nullptr, { "Bigger Thumbnails", "win.bigger", "<Primary>plus" }, { "Smaller Thumbnails", "win.smaller", "<Primary>minus" }, nullptr,
                                  { "Start Slideshow", "win.slideshow", "F5" }, { "Show or Hide Toolbar", "win.toggle-toolbar" } } }, ::WINDOW, HELP };
    }
    void activate() override;
    int command_line(GApplicationCommandLine *cl, const Strs &args) override;
    bool is_mount(GFile *f);
    void show_wanted();
};

struct Job { Vec<File> files; std::optional<Str> album; bool erase; Str device; };

struct Photos : Window {
    PhotosApp *app;
    std::shared_ptr<photolib::Library> lib;
    Source source;
    Strs keys;
    std::map<Str, int> paths;                               // where each key is
    Vec<Keep<Shot>> shots;
    std::map<Str, Keep<Shot>> shown_shots;                  // by address
    Keep<Device> device;
    Str query;
    int size;
    std::list<std::pair<Str, Ref<GdkPixbuf>>> thumbs;       // those used last at the end; NULL for one that was asked for
    std::map<Str, decltype(thumbs)::iterator> thumb_at;
    std::map<Str, Keep<Seen>> items;
    std::map<Source, GtkWidget *> rows;
    std::map<GtkWidget *, Source> sources;
    std::map<std::tuple<int, bool, bool, bool>, Ref<GdkPixbuf>> icons;
    std::set<std::pair<Str, int64_t>> known;
    guint save_timer = 0, look_timer = 0;
    bool busy = false, reading = false;
    Vec<Job> queue;
    Flag cancel, scan_stop, walk_cancel;
    struct Questions { std::mutex lock; std::list<std::function<void()>> todo; bool running = false; };
    std::shared_ptr<Questions> questions = std::make_shared<Questions>();       // cameras answer one question at a time
    Keep<Devices> devices;
    BigButton fav;
    GtkWidget *slider, *search, *side, *grid, *sw, *empty_title, *empty_text, *stack, *delete_after, *import_selected, *import_all, *device_bar, *progress, *progress_bar, *status;
    Ref<GtkListStore> model;

    explicit Photos(PhotosApp *a) : Window(a, "Photos", 920, 600), app(a), lib(a->lib)
    {
        size = std::max(SMALLEST, std::min(LARGEST, conf.whole("photos", "size")));
        act("import", [this] { import(); }); act("import-these", [this] { import_device(true); }); act("open", [this] { open(); }); act("reveal", [this] { auto m = mine(); if (!m.empty()) spawn({ "cheetah-finder", "--reveal", lib->path(m[0]) }); });
        act("favourite", [this] { favourite(); }); act("rotate-left", [this] { rotate(270); }); act("rotate-right", [this] { rotate(90); }); act("trash", [this] { trash(); }); act("export", [this] { export_originals(); });
        act("new-album", [this] { new_album(); }); act("rename-album", [this] { rename_album(); }); act("delete-album", [this] { delete_album(); }); act("remove-from-album", [this] { remove_from_album(); });
        act_text("sort", conf.text("photos", "sort"), [this](Str how) { conf.set("photos", "sort", how); refresh(); });
        act("bigger", [this] { gtk_range_set_value(GTK_RANGE(slider), size + 32); }); act("smaller", [this] { gtk_range_set_value(GTK_RANGE(slider), size - 32); });
        act("find", [this] { gtk_widget_grab_focus(search); }); act("slideshow", [this] { slideshow(); });

        Toolbar *bar = add_toolbar();
        bar->tool("folder-open", "Import", [this] { import(); }, 32, "Copy pictures into the library");
        bar->tool("folder-new", "New Album", [this] { new_album(); });
        fav = bar->tool("emblem-favorite", "Favourite", [this] { favourite(); });
        bar->space();
        slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, SMALLEST, LARGEST, 16);
        gtk_scale_set_draw_value(GTK_SCALE(slider), false); gtk_widget_set_size_request(slider, 130, -1); gtk_range_set_value(GTK_RANGE(slider), size);
        on(slider, "value-changed", [this] { resize_thumbs((int)gtk_range_get_value(GTK_RANGE(slider))); });
        bar->add(slider, "Size");
        search = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Name, date or album" }, { "width-chars", 18 } });
        on(search, "search-changed", [this] { query = strip(entry_text(search)); refresh(); });
        on(search, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { if (e->keyval != GDK_KEY_Escape) return false; gtk_entry_set_text(GTK_ENTRY(search), ""); gtk_widget_grab_focus(grid); return true; });
        bar->add(search, "Search");

        side = mk(GTK_TYPE_LIST_BOX, { { "selection-mode", GTK_SELECTION_BROWSE } });
        on(side, "row-selected", [this](GtkWidget *, GtkWidget *row) { auto i = sources.find(row); if (i != sources.end() && i->second != source) show_source(Source(i->second)); });
        on(side, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return side_press(e); });

        model = own(gtk_list_store_new(3, G_TYPE_STRING, GDK_TYPE_PIXBUF, G_TYPE_STRING));      // id, picture, tooltip
        grid = mk(GTK_TYPE_ICON_VIEW, { { "model", model.p }, { "pixbuf-column", 1 }, { "tooltip-column", 2 }, { "selection-mode", GTK_SELECTION_MULTIPLE }, { "margin", 10 }, { "row-spacing", 4 }, { "column-spacing", 4 }, { "item-padding", 4 } });
        on(grid, "selection-changed", [this] { update_status(); });
        on(grid, "item-activated", [this](GtkWidget *, GtkTreePath *p) { size_t n = gtk_tree_path_get_indices(p)[0]; if (n < keys.size()) open_item(Str(keys[n])); });
        on(grid, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return grid_press(e); });
        on(grid, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return grid_key(e); });
        gtk_icon_view_enable_model_drag_source(GTK_ICON_VIEW(grid), GDK_BUTTON1_MASK, targets(), 2, GDK_ACTION_COPY);
        on(grid, "drag-data-get", [this](GtkWidget *, GdkDragContext *, GtkSelectionData *data, guint info) { drag_get(data, info); });
        sw = scrolled(grid, { .h = GTK_POLICY_NEVER });
        for (auto *s : { "value-changed", "changed" }) on(adjustment(), s, [this] { look_soon(); });

        empty_title = label("", "title-2", { .x = .5 }); empty_text = label("", "", { .x = .5, .wrap = true, .max = 44, .justify = GTK_JUSTIFY_CENTER });
        GtkWidget *empty = vbox({ empty_title, empty_text }, { .spacing = 10, .margin = 30 });
        gtk_widget_set_valign(empty, GTK_ALIGN_CENTER); gtk_widget_set_halign(empty, GTK_ALIGN_CENTER);
        stack = mk(GTK_TYPE_STACK);
        gtk_stack_add_named(GTK_STACK(stack), sw, "grid"); gtk_stack_add_named(GTK_STACK(stack), empty, "empty");

        delete_after = mk(GTK_TYPE_CHECK_BUTTON, { { "label", "Delete from the device after importing" }, { "active", conf.text("photos", "after_import") == "delete" } });
        on(delete_after, "toggled", [this] { conf.set("photos", "after_import", gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(delete_after)) ? "delete" : "keep"); });
        import_selected = mk(GTK_TYPE_BUTTON, { { "label", "Import Selected" } }); on(import_selected, "clicked", [this] { import_device(true); });
        import_all = mk(GTK_TYPE_BUTTON, { { "label", "Import All" } }); on(import_all, "clicked", [this] { import_device(false); });
        device_bar = hbox({ delete_after, nullptr, import_selected, import_all }, { .margin = 6 });

        progress = mk(GTK_TYPE_PROGRESS_BAR, { { "show-text", true }, { "ellipsize", PANGO_ELLIPSIZE_MIDDLE }, { "valign", GTK_ALIGN_CENTER } });
        GtkWidget *stop = mk(GTK_TYPE_BUTTON, { { "label", "Cancel" } }); on(stop, "clicked", [this] { cancel.set(); });
        progress_bar = hbox({ X(progress), stop }, { .margin = 6 });

        GtkWidget *right = vbox({ X(stack), device_bar, progress_bar }, { .spacing = 0 });
        GtkWidget *left = scrolled(side, { .h = GTK_POLICY_NEVER, .frame = true });
        gtk_widget_set_size_request(left, 170, -1);
        GtkWidget *panes = mk(GTK_TYPE_PANED);
        gtk_paned_pack1(GTK_PANED(panes), left, false, false); gtk_paned_pack2(GTK_PANED(panes), right, true, false);
        pack(box, panes, true);
        status = label("", "aqua-small", { .x = .5 }); margins(status, -1, -1, 3, 3);
        pack(box, status);
        for (auto *x : { device_bar, progress_bar }) { gtk_widget_show_all(x); gtk_widget_hide(x); gtk_widget_set_no_show_all(x, true); }

        act_param("add-to", [this](Str n) { add_to(n, mine()); });
        drop_target(box, {});
        fill_side();
        devices = new Devices([this] { devices_changed(); }); devices->look();
        refresh();
        show_all();
        gtk_widget_grab_focus(grid);
        start_scan();
    }

    static const GtkTargetEntry *targets()
    {
        static GtkTargetEntry t[] = { { (char *)KEYS, GTK_TARGET_SAME_APP, 0 }, { (char *)"text/uri-list", 0, 1 } };
        return t;
    }
    GtkAdjustment *adjustment() { return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw)); }
    bool in_album() const { return source.kind == "album"; }
    bool on_device() const { return source.kind == "device"; }

    /* --- the source list */
    void fill_side()
    {
        sources.clear(); rows.clear();
        clear(side);
        auto heading = [&](const char *text) {
            GtkWidget *l = label(text, "aqua-strong"), *r = mk(GTK_TYPE_LIST_BOX_ROW, { { "selectable", false }, { "activatable", false } });
            margins(l, 8, -1, 8, 2); gtk_container_add(GTK_CONTAINER(r), l); gtk_container_add(GTK_CONTAINER(side), r);
        };
        auto row = [&](const Source &s, const Str &text, const char *icon, const char *tip = nullptr) {
            GtkWidget *pic = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU); gtk_image_set_pixel_size(GTK_IMAGE(pic), 16);
            GtkWidget *l = label(text); gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
            GtkWidget *h = hbox({ pic, X(l) }, { .spacing = 6 }); margins(h, 14, 6, 2, 2);
            GtkWidget *r = mk(GTK_TYPE_LIST_BOX_ROW); gtk_container_add(GTK_CONTAINER(r), h);
            if (tip) gtk_widget_set_tooltip_text(r, tip);
            sources[r] = s; rows[s] = r; gtk_container_add(GTK_CONTAINER(side), r);
            return r;
        };
        heading("Library");
        row({ "all" }, "All Photos", "image-x-generic"); row({ "favourites" }, "Favourites", "emblem-favorite"); row({ "unsorted" }, "Not in an Album", "image-x-generic"); row({ "last" }, "Last Import", "cheetah-clock");
        if (devices && !devices->list.empty()) {
            heading("Devices");
            for (auto &d : devices->list) row({ "device", d->id }, d->name, d->icon, d->name.c_str());
        }
        heading("Albums");
        for (auto &n : lib->album_names()) drop_target(row({ "album", n }, n, "folder", n.c_str()), n);
        gtk_widget_show_all(side);
        if (!rows.count(source)) source = {};
        gtk_list_box_select_row(GTK_LIST_BOX(side), GTK_LIST_BOX_ROW(rows[source]));
        Items spec = album_items();
        fill_menu(app->album_menu, spec.empty() ? Items{ { "No Albums Yet", "win.no-albums" } } : spec);
    }

    Items album_items() { Items out; for (auto &n : lib->album_names()) out.emplace_back(swap_all(n, "_", "__"), "win.add-to::" + n); return out; }
    void forget_thumbs() { thumbs.clear(); thumb_at.clear(); }

    void show_source(const Source &s)
    {
        walk_cancel.set();
        source = s; shots.clear(); device = {};
        if (auto i = rows.find(s); i != rows.end() && (GtkWidget *)gtk_list_box_get_selected_row(GTK_LIST_BOX(side)) != i->second) gtk_list_box_select_row(GTK_LIST_BOX(side), GTK_LIST_BOX_ROW(i->second));
        if (on_device()) open_device(s.name);
        if (device) forget_thumbs();
        refresh();
        gtk_adjustment_set_value(adjustment(), 0);
    }

    bool side_press(GdkEventButton *e)
    {
        GtkListBoxRow *row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(side), (int)e->y);
        auto i = sources.find((GtkWidget *)row);
        if (e->button != 3 || !row || i == sources.end() || i->second.kind != "album") return false;
        gtk_list_box_select_row(GTK_LIST_BOX(side), row);
        popup(side, { { "Rename Album…", "win.rename-album" }, { "Delete Album…", "win.delete-album" } }, e);
        return true;
    }

    /* --- the grid */
    void refresh()
    {
        Strs chosen = selected();
        if (device) {
            Strs words = words_of(fold(query));
            keys.clear();
            for (auto &s : shots) { Str n = fold(s->name); if (std::all_of(words.begin(), words.end(), [&](auto &x) { return ::has(n, x); })) keys.push_back(s->uri); }
        } else if (on_device()) keys.clear();
        else keys = lib->select(source, conf.text("photos", "sort"), query);
        double top = gtk_adjustment_get_value(adjustment());
        gtk_icon_view_set_model(GTK_ICON_VIEW(grid), nullptr);
        gtk_list_store_clear(model);
        known.clear();
        if (device) known = lib->known();
        paths.clear();
        for (auto &k : keys) { paths[k] = paths.size(); gtk_list_store_insert_with_values(model, nullptr, -1, 0, k.c_str(), 1, picture(k).p, 2, tip(k).c_str(), -1); }
        gtk_icon_view_set_model(GTK_ICON_VIEW(grid), GTK_TREE_MODEL(model.p));
        gtk_icon_view_set_item_width(GTK_ICON_VIEW(grid), size);
        for (auto &k : chosen) if (auto i = paths.find(k); i != paths.end()) select_path(i->second);
        gtk_adjustment_set_value(adjustment(), top);
        if (keys.empty()) say_empty();
        gtk_stack_set_visible_child_name(GTK_STACK(stack), keys.empty() ? "empty" : "grid");
        show(device_bar, on_device());
        update_status();
        look_soon();
    }
    void select_path(int n) { GtkTreePath *p = gtk_tree_path_new_from_indices(n, -1); gtk_icon_view_select_path(GTK_ICON_VIEW(grid), p); gtk_tree_path_free(p); }

    void say_empty()
    {
        Str a, b;
        if (!query.empty()) { a = "Nothing Found"; b = fmt("No photo here matches “%s”.", query); }
        else if (on_device()) { a = reading ? "Reading the Device…" : "No Photos"; b = reading ? "Unlock a phone and allow access if it asks." : "No pictures were found in the DCIM folder of this device."; }
        else if (lib->empty()) { a = "No Photos Yet"; b = "Drop pictures or folders here, or choose File › Import.\nA camera, phone or memory card appears at the left when you plug it in."; }
        else if (source.kind == "favourites") { a = "No Favourites"; b = "Select a photo and click Favourite."; }
        else if (source.kind == "unsorted") { a = "Nothing Outside the Albums"; b = "Every photo is in an album."; }
        else if (source.kind == "last") { a = "Nothing Imported Lately"; b = "The photos you import next appear here."; }
        else { a = "This Album is Empty"; b = "Drag photos onto its name at the left, or choose Album › Add to Album."; }
        set_label(empty_title, a); set_label(empty_text, b);
    }

    bool imported(const Str &k) { auto &s = shown_shots.at(k); return known.count({ fold(s->name), s->size }); }

    Str tip(const Str &k)
    {
        if (device) return markup(shown_shots.at(k)->name + (imported(k) ? "\nAlready imported" : ""));
        return markup(base_name(k) + "\n" + swap_all(lib->photo(k)["date"].text(), "T", " "));
    }

    /* The cell for a photo: its thumbnail if it has arrived, else a plain icon.  Always the same size. */
    Ref<GdkPixbuf> picture(const Str &k)
    {
        auto at = thumb_at.find(k);
        Ref<GdkPixbuf> pb = at == thumb_at.end() ? nullptr : at->second->second;
        const bool movie = photolib::is_movie(device ? shown_shots.at(k)->name : k), done = device && imported(k);
        Json p = device ? Json::object() : lib->photo(k);
        const bool liked = p["favourite"].truth();
        const int64_t turn = p["rotate"].whole();
        const std::tuple kind{ size, movie, liked, done };
        if (!pb) if (auto i = icons.find(kind); i != icons.end()) return i->second;
        Surface s(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size));
        {
            Paint cr(s);
            double x = 4, y = 4, w = size - 8, h = size - 8;
            if (pb) {
                if (turn) if (auto t = own(gdk_pixbuf_rotate_simple(pb, turn == 90 ? GDK_PIXBUF_ROTATE_CLOCKWISE : turn == 180 ? GDK_PIXBUF_ROTATE_UPSIDEDOWN : turn == 270 ? GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE : GDK_PIXBUF_ROTATE_NONE))) pb = t;
                double pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb), f = std::min((size - 4) / pw, (size - 4) / ph);
                w = std::max(1., pw * f); h = std::max(1., ph * f); x = nearest((size - w) / 2); y = nearest((size - h) / 2);
                cairo_set_source_rgba(cr, 0, 0, 0, .3); cairo_rectangle(cr, x, y + 1, w + 1, h + 1); cairo_fill(cr);
                cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, w / pw, h / ph);
                gdk_cairo_set_source_pixbuf(cr, pb, 0, 0); cairo_paint_with_alpha(cr, done ? .45 : 1); cairo_restore(cr);
            } else if (auto info = own(gtk_icon_theme_lookup_icon(gtk_icon_theme_get_default(), movie ? "video-x-generic" : "image-x-generic", size * 2 / 3, GTK_ICON_LOOKUP_FORCE_SIZE))) {
                if (auto icon = own(gtk_icon_info_load_icon(info, nullptr))) { gdk_cairo_set_source_pixbuf(cr, icon, size / 6, size / 6); cairo_paint_with_alpha(cr, done ? .45 : 1); }
            }
            if (movie && pb) {                              // a play mark
                cairo_set_source_rgba(cr, 0, 0, 0, .55); cairo_arc(cr, x + 12, y + h - 12, 8, 0, 6.3); cairo_fill(cr);
                cairo_set_source_rgb(cr, 1, 1, 1); cairo_move_to(cr, x + 9.5, y + h - 16); cairo_line_to(cr, x + 16.5, y + h - 12); cairo_line_to(cr, x + 9.5, y + h - 8); cairo_fill(cr);
            }
            if (liked) badge(cr, x + w - 11, y + h - 11, { .93, .25, .35 }, { { -4, -1 }, { -2, -3.5 }, { 0, -1.5 }, { 2, -3.5 }, { 4, -1 }, { 0, 4 } }, true);
            if (done) badge(cr, x + w - 11, y + h - 11, { .2, .6, .25 }, { { -4, 0 }, { -1, 3 }, { 4, -3 } }, false);
        }
        auto out = own(gdk_pixbuf_get_from_surface(s, 0, 0, size, size));
        if (!pb) icons[kind] = out;
        return out;
    }

    static void badge(cairo_t *cr, double x, double y, const RGB &colour, const Vec<std::pair<double, double>> &points, bool filled)
    {
        rgb(cr, colour); cairo_arc(cr, x, y, 8.5, 0, 6.3); cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 2);
        for (size_t n = 0; n < points.size(); n++) (n ? cairo_line_to : cairo_move_to)(cr, x + points[n].first, y + points[n].second);
        if (filled) { cairo_close_path(cr); cairo_fill(cr); } else cairo_stroke(cr);
    }

    void redraw(const Str &k)
    {
        auto i = paths.find(k);
        GtkTreeIter it;
        if (i != paths.end() && gtk_tree_model_iter_nth_child(GTK_TREE_MODEL(model.p), &it, nullptr, i->second)) gtk_list_store_set(model, &it, 1, picture(k).p, -1);
    }

    void resize_thumbs(int n)
    {
        if (n == size) return;
        size = n;
        conf.set("photos", "size", n);
        icons.clear();
        refresh();
    }

    void look_soon() { if (!look_timer) look_timer = after(60, [this] { look(); }); }
    void look()                                             // asks for the thumbnails of what is on screen, and a little beyond
    {
        look_timer = 0;
        int first = 0, last = 40;
        GtkTreePath *a, *b;
        if (gtk_icon_view_get_visible_range(GTK_ICON_VIEW(grid), &a, &b)) { first = gtk_tree_path_get_indices(a)[0]; last = gtk_tree_path_get_indices(b)[0]; gtk_tree_path_free(a); gtk_tree_path_free(b); }
        for (int n = std::max(0, first - 8); n < std::min((int)keys.size(), last + 24); n++) want(Str(keys[n]));
    }

    void set_thumb(const Str &k, const Ref<GdkPixbuf> &pb)
    {
        if (auto i = thumb_at.find(k); i != thumb_at.end()) thumbs.erase(i->second);
        thumbs.emplace_back(k, pb); thumb_at[k] = std::prev(thumbs.end());
    }
    void keep(const Str &k, const Ref<GdkPixbuf> &pb)
    {
        set_thumb(k, pb);
        while (thumbs.size() > KEPT) {
            Str old = thumbs.front().first;
            thumb_at.erase(old); thumbs.pop_front(); items.erase(old);
            redraw(old);
        }
        redraw(k);
    }

    void want(const Str &k)
    {
        if (auto i = thumb_at.find(k); i != thumb_at.end()) { thumbs.splice(thumbs.end(), thumbs, i->second); return; }
        Str path;
        if (device) {
            Keep<Shot> shot = shown_shots.at(k);
            if (g_file_has_uri_scheme(shot->file, "file")) path = take(g_file_get_path(shot->file));
            if (path.empty()) {                             // asked for again later if the camera is busy now
                if (!busy) { set_thumb(k, nullptr); ask_device(k, shot); }
                return;
            }
        } else path = lib->path(k);
        Keep<Seen> &item = items[k];
        if (!item) {
            struct stat st;
            if (stat(path.c_str(), &st)) { items.erase(k); return; }
            item = new Seen(path, st.st_mtim.tv_sec, st.st_size);
        }
        Keep<Seen> i = item;
        auto pb = images::thumbnail(i, 256, [me = Keep<Photos>(this), i, k] { auto j = me->items.find(k); if (!me->gone && i->cache->thumb && j != me->items.end() && j->second.p == i.p) me->keep(k, i->cache->thumb); });
        if (pb) keep(k, pb);
    }

    /* On the camera's own thread: the small picture inside the file, or gvfs's preview. */
    static Ref<GdkPixbuf> device_thumb(Shot *shot)
    {
        Ref<GdkPixbuf> pb;
        Err e;
        if (!photolib::is_movie(shot->name)) {
            auto in = own(g_file_read(shot->file, nullptr, &e));
            if (!in) return nullptr;
            GBytes *b = g_input_stream_read_bytes(G_INPUT_STREAM(in.p), 192 * 1024, nullptr, &e);
            if (!b) return nullptr;
            gsize n;
            const char *data = (const char *)g_bytes_get_data(b, &n);
            photolib::Exif x = photolib::exif_bytes(View(data, n));
            g_bytes_unref(b);
            if (!g_input_stream_close(G_INPUT_STREAM(in.p), nullptr, nullptr)) return nullptr;
            if (x.thumb) {
                auto loader = own(gdk_pixbuf_loader_new());
                bool ok = gdk_pixbuf_loader_write(loader, (const guchar *)x.thumb->data(), x.thumb->size(), nullptr);
                if (!gdk_pixbuf_loader_close(loader, nullptr) || !ok) return nullptr;
                pb = Ref<GdkPixbuf>(gdk_pixbuf_loader_get_pixbuf(loader));
                int turn = x.turn == 3 ? 180 : x.turn == 6 ? 270 : x.turn == 8 ? 90 : 0;
                if (pb && turn) pb = own(gdk_pixbuf_rotate_simple(pb, (GdkPixbufRotation)turn));
            }
        }
        if (!pb) {
            auto info = own(g_file_query_info(shot->file, "preview::icon", G_FILE_QUERY_INFO_NONE, nullptr, nullptr));
            GObject *icon = info ? g_file_info_get_attribute_object(info, "preview::icon") : nullptr;
            auto in = icon && G_IS_LOADABLE_ICON(icon) ? own(g_loadable_icon_load(G_LOADABLE_ICON(icon), 256, nullptr, nullptr, nullptr)) : Ref<GInputStream>();
            if (in) pb = own(gdk_pixbuf_new_from_stream_at_scale(in, 256, 256, true, nullptr, nullptr));
            if (pb) pb = own(gdk_pixbuf_apply_embedded_orientation(pb));
        }
        return pb;
    }
    void ask_device(const Str &k, const Keep<Shot> &shot)
    {
        std::lock_guard l(questions->lock);
        questions->todo.push_back([me = Keep<Photos>(this), k, shot] { if (auto pb = device_thumb(shot)) idle([me, k, pb] { if (!me->gone && me->paths.count(k) && me->device) me->keep(k, pb); }); });
        if (questions->running) return;
        questions->running = true;
        thread([q = questions] {
            for (;;) {
                std::function<void()> f;
                { std::lock_guard l(q->lock); if (q->todo.empty()) { q->running = false; return; } f = std::move(q->todo.front()); q->todo.pop_front(); }
                f();
            }
        });
    }

    Strs selected()
    {
        Strs out;
        if (!gtk_icon_view_get_model(GTK_ICON_VIEW(grid))) return out;
        GList *l = gtk_icon_view_get_selected_items(GTK_ICON_VIEW(grid));
        Vec<size_t> at;
        for (GList *i = l; i; i = i->next) at.push_back(gtk_tree_path_get_indices((GtkTreePath *)i->data)[0]);
        g_list_free_full(l, (GDestroyNotify)gtk_tree_path_free);
        std::sort(at.begin(), at.end());
        for (size_t n : at) if (n < keys.size()) out.push_back(keys[n]);
        return out;
    }
    Strs mine() { return on_device() ? Strs() : selected(); }       // the selected library photos; none while a camera is shown

    void update_status()
    {
        Strs chosen = selected(), names;
        if (device) for (auto &k : keys) names.push_back(shown_shots.at(k)->name);
        Str text = count_text(device ? names : keys);
        if (!chosen.empty()) text += fmt(", %d selected", chosen.size());
        if (reading) text = "Reading… " + text;
        set_label(status, text);
        bool any = !on_device() && !chosen.empty();
        for (auto *n : { "open", "favourite", "rotate-left", "rotate-right", "trash", "export", "reveal", "add-to" }) enable(n, any);
        enable("remove-from-album", in_album() && any); enable("rename-album", in_album()); enable("delete-album", in_album());
        gtk_widget_set_sensitive(fav, any);
        gtk_widget_set_sensitive(import_selected, !chosen.empty() && !busy);
        gtk_widget_set_sensitive(import_all, !shots.empty() && !busy);
    }

    bool grid_press(GdkEventButton *e)
    {
        if (e->button != 3) return false;
        GtkIconView *g = GTK_ICON_VIEW(grid);
        GtkTreePath *p = gtk_icon_view_get_path_at_pos(g, (int)e->x, (int)e->y);
        if (p && !gtk_icon_view_path_is_selected(g, p)) { gtk_icon_view_unselect_all(g); gtk_icon_view_select_path(g, p); }
        gtk_widget_grab_focus(grid);
        if (!p) return true;
        gtk_tree_path_free(p);
        if (device) { popup(grid, { { "Import", "win.import-these" } }, e); return true; }
        Items spec{ { "Open", "win.open" }, { "Show in Finder", "win.reveal" }, nullptr, { all_liked(mine()) ? "Remove from Favourites" : "Add to Favourites", "win.favourite" }, { "Rotate Left", "win.rotate-left" }, { "Rotate Right", "win.rotate-right" }, nullptr, { "Add to Album", album_items() + Items{ nullptr, { "New Album…", "win.new-album" } } } };
        if (in_album() || on_device()) spec.push_back({ "Remove from Album", "win.remove-from-album" });
        popup(grid, spec + Items{ nullptr, { "Export Originals…", "win.export" }, { "Move to Trash", "win.trash" } }, e);
        return true;
    }

    bool grid_key(GdkEventKey *e)
    {
        if ((e->keyval == GDK_KEY_Delete || e->keyval == GDK_KEY_KP_Delete) && !mine().empty()) { if (in_album()) remove_from_album(); else trash(); return true; }
        if (e->keyval == GDK_KEY_space) { slideshow(); return true; }
        return false;
    }

    /* --- drag and drop */
    void drag_get(GtkSelectionData *data, guint info)
    {
        Strs chosen = mine();
        if (info == 0) { Str s = join("\n", chosen); gtk_selection_data_set(data, gtk_selection_data_get_target(data), 8, (const guchar *)s.data(), s.size()); return; }
        Vec<char *> uris;
        for (auto &k : chosen) uris.push_back(g_strdup(uri_of(lib->path(k)).c_str()));
        uris.push_back(nullptr);
        gtk_selection_data_set_uris(data, uris.data());
        for (char *u : uris) g_free(u);
    }

    void drop_target(GtkWidget *target, const std::optional<Str> &album)
    {
        gtk_drag_dest_set(target, GTK_DEST_DEFAULT_ALL, targets(), 2, GDK_ACTION_COPY);
        on(target, "drag-data-received", [this, album](GtkWidget *, GdkDragContext *context, int, int, GtkSelectionData *data, guint info) {
            if (info == 0) {
                int n = 0;
                const guchar *s = gtk_selection_data_get_data_with_length(data, &n);
                if (album) add_to(*album, split(View((const char *)s, std::max(0, n)), "\n"));
            } else if (gtk_drag_get_source_widget(context) != grid) {
                Vec<File> files;
                char **uris = gtk_selection_data_get_uris(data);
                for (char **u = uris; u && *u; u++) files.push_back(own(g_file_new_for_uri(*u)));
                g_strfreev(uris);
                import_files(files, album);
            }
        });
    }

    /* --- saving and scanning */
    void touch() { if (!save_timer) save_timer = after(600, [this] { save(); }); }
    void save()
    {
        save_timer = 0;
        try { lib->save(); } catch (const Trouble &e) { alert(this, "The library could not be saved.", e.what()); }
    }

    void start_scan()
    {
        busy = true;
        if (!lib->damaged.empty()) alert(this, "The library’s list could not be read.", fmt("It was kept as %s and is being rebuilt from the pictures. Albums and favourites are in the old file.", base_name(lib->damaged)));
        if (lib->readonly) alert(this, "The library cannot be written.", "library.json could not be read, or a newer version of Photos made it. Changes will not be saved.");
        threaded([lib = lib, stop = photolib::Stopped(scan_stop)] { lib->scan(stop); return 0; }, [me = Keep<Photos>(this)](int, std::optional<Str> error) {
            me->busy = false;
            if (me->gone) return;
            if (error) alert(me.p, "The library could not be checked.", *error);
            me->save();
            me->items.clear(); me->forget_thumbs();
            me->fill_side(); me->refresh(); me->next_import();
        });
    }

    void destroyed() override
    {
        cancel.set(); walk_cancel.set(); scan_stop.set();
        stop(save_timer); stop(look_timer);
        devices->close();
        { std::lock_guard l(questions->lock); questions->todo.clear(); }
        try { lib->save(); } catch (const std::exception &e) { fprintf(stderr, "photos: could not save: %s\n", e.what()); }
        app->win = nullptr;
    }

    /* --- import */
    void import_files(const Vec<File> &files, const std::optional<Str> &album = {}) { queue.push_back({ files, album, false, "" }); next_import(); }       // files or folders, from a dialog, a drop or the command line

    void import_device(bool only_selected)
    {
        if (!device) return;
        Vec<File> files;
        if (only_selected) for (auto &k : selected()) files.push_back(shown_shots.at(k)->file);
        else for (auto &s : shots) files.push_back(s->file);
        if (files.empty()) return;
        queue.push_back({ files, {}, (bool)gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(delete_after)), device->name });
        next_import();
    }

    void say_progress(double f, const Str &t) { gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress), f); gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress), t.c_str()); }

    void next_import()
    {
        if (busy || queue.empty()) return;
        Job job = queue.front();
        queue.erase(queue.begin());
        busy = true;
        cancel.clear();
        say_progress(0, "Looking for pictures…"); gtk_widget_show(progress_bar);
        update_status();
        Keep<Photos> me(this);
        auto last = std::make_shared<int64_t>(0);
        photolib::Progress tell = [me, last](int n, int total, const Str &name) {
            int64_t now = g_get_monotonic_time();
            if (now - *last < 80000 && n < total) return;
            *last = now;
            idle([me, n, total, name] { if (!me->gone) me->say_progress((double)n / std::max(1, total), fmt("Importing %d of %d: %s", std::min(n + 1, total), total, name)); });
        };
        threaded([lib = lib, job, stop = photolib::Stopped(cancel), tell] {
            photolib::Failures errors;
            Vec<File> files;
            for (auto &f : job.files) {
                size_t before = files.size();
                photolib::walk(f, [&](const File &g, const photolib::Info &) { files.push_back(g); }, stop, &errors);
                if (files.size() == before && !g_file_query_exists(f, nullptr)) errors.emplace_back(photolib::basename(f), "It could not be found.");
            }
            photolib::Report r = lib->import_files(files, job.album, stop, tell);
            r.failed.insert(r.failed.begin(), errors.begin(), errors.end());
            r.cancelled = r.cancelled || stop();
            return r;
        }, [me, job](const photolib::Report &r, std::optional<Str> error) {
            me->busy = false;
            if (me->gone) return;
            gtk_widget_hide(me->progress_bar);
            if (error) { alert(me.p, "The import failed.", *error); me->next_import(); return; }
            me->fill_side();
            me->refresh();
            Str summary = r.added.empty() ? "Nothing new was imported" : count_text(r.added) + " imported";
            if (r.duplicates) summary += fmt(", %d already in the library", r.duplicates);
            set_label(me->status, (r.cancelled ? "Cancelled. " : "") + summary + ".");
            failures(me, "Some files could not be imported.", r.failed);
            if (job.erase && !r.verified.empty() && !r.cancelled) me->ask_delete(job.device, r.verified);
            me->next_import();
        });
    }

    void ask_delete(const Str &name, const Vec<photolib::Copied> &verified)
    {
        alert(this, fmt("Delete %s from “%s”?", counted(verified.size(), "item"), name), "The copies in the library have been checked. Deleting from the device cannot be undone.", { .buttons = { "Keep", "Delete" }, .def = "Keep" }, [me = Keep<Photos>(this), name, verified](Str b) {
            if (b != "Delete" || me->gone) return;
            me->busy = true;
            gtk_progress_bar_set_text(GTK_PROGRESS_BAR(me->progress), fmt("Deleting from %s…", name).c_str()); gtk_progress_bar_pulse(GTK_PROGRESS_BAR(me->progress)); gtk_widget_show(me->progress_bar); me->cancel.clear();
            threaded([lib = me->lib, verified, stop = photolib::Stopped(me->cancel)] { return lib->delete_sources(verified, stop); }, [me](const std::pair<int, photolib::Failures> &result, std::optional<Str> error) {
                me->busy = false;
                if (me->gone) return;
                gtk_widget_hide(me->progress_bar);
                if (error) alert(me.p, "The pictures could not be deleted.", *error);
                else failures(me, "Some files could not be deleted from the device.", result.second);
                if (me->device) { me->open_device(Str(me->device->id)); me->refresh(); }
                me->next_import();
            });
        });
    }

    /* --- devices */
    void devices_changed()
    {
        fill_side();
        if (on_device() && std::none_of(devices->list.begin(), devices->list.end(), [&](auto &d) { return d->id == source.name; })) show_source({});
        if (app->wanted) app->show_wanted();
    }

    void open_device(const Str &ident)
    {
        walk_cancel.set();
        walk_cancel = Flag();
        Keep<Device> d;
        for (auto &x : devices->list) if (x->id == ident) { d = x; break; }
        shots.clear(); shown_shots.clear(); forget_thumbs();
        if (!d) return;
        device = d; reading = true;
        if (d->mount) { read_device(d, walk_cancel); return; }
        auto op = own(gtk_mount_operation_new(w));
        struct Wait { Keep<Photos> me; Keep<Device> d; Flag cancel; Ref<GMountOperation> op; };
        g_volume_mount(d->volume, G_MOUNT_MOUNT_NONE, op, nullptr, [](GObject *volume, GAsyncResult *result, gpointer p) {
            std::unique_ptr<Wait> wait((Wait *)p);
            auto &[me, d, cancel, op] = *wait;
            Err e;
            if (!g_volume_mount_finish(G_VOLUME(volume), result, &e)) {
                me->reading = false;
                if (me->gone) return;
                if (!cancel.is_set()) me->refresh();
                if (!e.is(G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED)) alert(me.p, fmt("“%s” could not be opened.", d->name), e.text());
                return;
            }
            d->mount = own(g_volume_get_mount(G_VOLUME(volume)));
            if (d->mount) d->root = own(g_mount_get_root(d->mount));
            if (!cancel.is_set() && d->mount) me->read_device(d, cancel);
        }, new Wait{ this, d, walk_cancel, Ref<GMountOperation>(op) });
    }

    void read_device(const Keep<Device> &d, const Flag &stop)
    {
        threaded([d, stop = photolib::Stopped(stop)] {
            Vec<Keep<Shot>> found;
            for (auto &folder : photolib::camera_folders(d->root, stop)) photolib::walk(folder, [&](const File &g, const photolib::Info &i) { found.push_back(new Shot(g, i)); }, stop);
            return found;
        }, [me = Keep<Photos>(this), d, stop](Vec<Keep<Shot>> found, std::optional<Str> error) {
            if (stop.is_set() || me->device.p != d.p) return;
            me->reading = false;
            if (error) alert(me.p, fmt("“%s” could not be read.", d->name), *error);
            std::stable_sort(found.begin(), found.end(), [](auto &a, auto &b) { return std::tie(a->mtime, a->name) < std::tie(b->mtime, b->name); });
            me->shots = found;
            me->shown_shots.clear();
            for (auto &s : found) me->shown_shots[s->uri] = s;
            me->refresh();
        });
    }

    /* --- actions */
    void import()
    {
        GtkWidget *d = mk(GTK_TYPE_FILE_CHOOSER_DIALOG, { { "title", "Import" }, { "transient-for", w }, { "modal", true }, { "action", GTK_FILE_CHOOSER_ACTION_OPEN }, { "select-multiple", true } });
        gtk_dialog_add_button(GTK_DIALOG(d), "Import a Folder…", 1); gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
        style(gtk_dialog_add_button(GTK_DIALOG(d), "Import", GTK_RESPONSE_OK), "default");
        gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK); gtk_window_set_default_size(GTK_WINDOW(d), 640, 420);
        GtkFileFilter *f = gtk_file_filter_new();
        gtk_file_filter_set_name(f, "Pictures and Movies");
        Strs ends = photolib::PICTURES;
        ends.insert(ends.end(), photolib::MOVIES.begin(), photolib::MOVIES.end());
        std::sort(ends.begin(), ends.end());
        for (auto &e : ends) { gtk_file_filter_add_pattern(f, ("*" + e).c_str()); gtk_file_filter_add_pattern(f, ("*" + upper(e)).c_str()); }
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), f);
        on(d, "response", [me = Keep<Photos>(this)](GtkWidget *d, int r) {
            Vec<File> files;
            GSList *l = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(d));
            for (GSList *i = l; i; i = i->next) files.push_back(own(g_file_new_for_path((char *)i->data)));
            g_slist_free_full(l, g_free);
            gtk_widget_destroy(d);
            if (me->gone) return;
            if (r == GTK_RESPONSE_OK && !files.empty()) me->import_files(files);
            else if (r == 1) file_dialog(me.p, { .title = "Import a Folder", .folders = true }, [me](Str p) { if (!me->gone) me->import_files({ own(g_file_new_for_path(p.c_str())) }); });
        });
        gtk_widget_show_all(d);
    }

    /* What Preview's previous and next go through: the pictures on screen, in their order. */
    Str write_order()
    {
        Str list, file = path_join(g_get_user_runtime_dir(), "cheetah-photos-order");
        for (auto &k : keys) if (!photolib::is_movie(k)) { list += lib->path(k); list += '\0'; }
        try { replace_file(file, list); } catch (const Trouble &) { return ""; }
        return file;
    }

    void open_item(const Str &k)
    {
        if (device) { gtk_icon_view_unselect_all(GTK_ICON_VIEW(grid)); select_path(paths.at(k)); import_device(true); return; }
        Strs argv{ photolib::is_movie(k) ? "cheetah-player" : "cheetah-preview", lib->path(k) };
        if (!photolib::is_movie(k)) if (Str order = write_order(); !order.empty()) argv.insert(argv.begin() + 1, "--order=" + order);
        if (!spawn(argv)) alert(this, fmt("“%s” could not be opened.", base_name(k)));
    }
    void open() { Strs m = mine(); for (size_t n = 0; n < m.size() && n < 10; n++) open_item(m[n]); }

    bool all_liked(const Strs &k) { return std::all_of(k.begin(), k.end(), [&](auto &x) { return lib->photo(x)["favourite"].truth(); }); }
    void favourite()
    {
        Strs chosen = mine();
        if (chosen.empty()) return;
        bool like = !all_liked(chosen);
        lib->set_favourite(chosen, like); touch();
        if (source.kind == "favourites") refresh(); else for (auto &k : chosen) redraw(k);
    }

    void rotate(int by)
    {
        Strs chosen = mine();
        if (chosen.empty()) return;
        lib->rotate(chosen, by); touch();
        for (auto &k : chosen) redraw(k);
        set_label(status, "Turned in Photos only; the original file is unchanged.");
    }

    void trash()
    {
        Strs chosen = mine();
        if (chosen.empty()) return;
        alert(this, fmt("Move %s to the Trash?", counted(chosen.size(), "item")), "They are removed from the library and all albums.", { .buttons = { "Cancel", "Move to Trash" }, .def = "Cancel" }, [me = Keep<Photos>(this), chosen](Str b) {
            if (b != "Move to Trash" || me->gone) return;
            auto failed = me->lib->trash(chosen); me->touch(); me->refresh();
            failures(me, "Some photos could not be moved to the Trash.", failed);
        });
    }

    void export_originals()
    {
        Strs chosen = mine();
        if (chosen.empty()) return;
        file_dialog(this, { .title = "Export Originals", .folders = true }, [me = Keep<Photos>(this), chosen](Str folder) {
            threaded([lib = me->lib, chosen, folder] { return lib->export_to(chosen, folder); }, [me, chosen](photolib::Failures failed, std::optional<Str> error) {
                if (me->gone) return;
                set_label(me->status, counted((int64_t)chosen.size() - (int64_t)failed.size(), "item") + " exported.");
                if (failed.empty() && error) failed.emplace_back("Export", *error);
                failures(me, "Some photos could not be exported.", failed);
            });
        });
    }

    void add_to(const Str &name, const Strs &chosen) { lib->add_to_album(name, chosen); touch(); if (source.kind == "unsorted" || (in_album() && source.name == name)) refresh(); }

    void new_album()
    {
        Strs chosen = mine();
        ask_text(this, "Name of the new album:", { .value = "Untitled Album", .ok = "Create", .detail = chosen.empty() ? Str() : fmt("The %s selected will be put in it.", counted(chosen.size())) }, [me = Keep<Photos>(this), chosen](Str text) {
            if (me->gone) return;
            Str name = me->lib->new_album(text);
            me->lib->add_to_album(name, chosen); me->touch();
            me->source = { "album", name };
            me->walk_cancel.set(); me->device = {}; me->reading = false;
            me->fill_side(); me->refresh();
        });
    }

    void rename_album()
    {
        if (!in_album()) return;
        ask_text(this, "Rename the album:", { .value = source.name, .ok = "Rename" }, [me = Keep<Photos>(this), old = source.name](Str text) {
            if (me->gone) return;
            Str name = me->lib->rename_album(old, text);
            if (name == old && strip(text) != old) alert(me.p, "The album could not be renamed.", "Choose a name that no other album has.");
            me->source = { "album", name }; me->touch(); me->fill_side();
        });
    }

    void delete_album()
    {
        if (!in_album()) return;
        alert(this, fmt("Delete the album “%s”?", source.name), "The photos stay in the library.", { .buttons = { "Cancel", "Delete" }, .def = "Cancel" }, [me = Keep<Photos>(this), name = source.name](Str b) {
            if (b != "Delete" || me->gone) return;
            me->lib->delete_album(name); me->touch();
            me->fill_side(); me->show_source({});
        });
    }

    void remove_from_album() { Strs m = mine(); if (in_album() && !m.empty()) { lib->remove_from_album(source.name, m); touch(); refresh(); } }

    void act_select_all() override
    {
        GtkWidget *f = gtk_window_get_focus(w);
        if (f && GTK_IS_EDITABLE(f)) gtk_editable_select_region(GTK_EDITABLE(f), 0, -1);
        else { gtk_icon_view_select_all(GTK_ICON_VIEW(grid)); gtk_widget_grab_focus(grid); }
    }

    void slideshow()
    {
        if (on_device()) return;
        Strs chosen = selected(), all = chosen.size() > 1 ? chosen : keys;
        std::erase_if(all, photolib::is_movie);
        if (all.empty()) return;
        size_t start = chosen.size() == 1 ? std::find(all.begin(), all.end(), chosen[0]) - all.begin() : 0;
        Vec<std::pair<Str, int>> pictures;
        for (auto &k : all) pictures.emplace_back(lib->path(k), lib->photo(k)["rotate"].whole());
        new Slideshow(this, pictures, start < all.size() ? start : 0);
    }
};

void PhotosApp::activate()
{
    if (!win) { lib = std::make_shared<photolib::Library>(conf.text("photos", "library")); win = new Photos(this); }
    win->present();
}

int PhotosApp::command_line(GApplicationCommandLine *cl, const Strs &args)
{
    activate();
    Vec<File> cards, rest;
    for (auto &a : args) {
        if (a.starts_with("--")) continue;
        File f = own(g_application_command_line_create_file_for_arg(cl, a.c_str()));
        /* a camera plugged in opens Photos with its address: show it, do not import it all unasked */
        (is_mount(f) && (phone(f) || g_file_query_exists(own(g_file_get_child(f, "DCIM")), nullptr)) ? cards : rest).push_back(f);
    }
    if (!cards.empty()) { wanted = cards[0]; show_wanted(); }
    if (!rest.empty()) win->import_files(rest);
    return 0;
}

bool PhotosApp::is_mount(GFile *f)
{
    bool is = false;
    GList *l = g_volume_monitor_get_mounts(own(g_volume_monitor_get()));
    for (GList *i = l; i; i = i->next) is = is || g_file_equal(own(g_mount_get_root((GMount *)i->data)), f);
    g_list_free_full(l, g_object_unref);
    return is;
}

void PhotosApp::show_wanted()
{
    for (auto &d : win->devices->list) if (d->root && (g_file_equal(d->root, wanted) || g_file_has_prefix(wanted, d->root))) { Str id = d->id; wanted = nullptr; win->show_source({ "device", id }); return; }
}

PROGRAM(PhotosApp)
