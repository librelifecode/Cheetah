/* Preview: pictures and PDF documents.
 *
 * PDF pages scroll one after another; their text can be searched, selected and copied. Pictures can be
 * turned, cropped, resized, adjusted and exported in another format. The sidebar shows the pages, or the
 * pictures in the folder. */
#include "markup.h"
#include "model.h"
#include "pictures.h"
#include "viewer.h"

#include <cerrno>
#include <cmath>
#include <sys/stat.h>

using namespace viewer;
constexpr int THUMB = 112;

static int64_t changed_at(const Str &p) { struct stat st; return stat(p.c_str(), &st) ? -1 : (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec; }
static Str guess(const Str &p) { return take(g_content_type_guess(p.c_str(), nullptr, 0, nullptr)); }
static double value(GtkWidget *w) { return GTK_IS_RANGE(w) ? gtk_range_get_value(GTK_RANGE(w)) : gtk_spin_button_get_value(GTK_SPIN_BUTTON(w)); }
static void put(GtkWidget *w, double v) { if (GTK_IS_RANGE(w)) gtk_range_set_value(GTK_RANGE(w), v); else gtk_spin_button_set_value(GTK_SPIN_BUTTON(w), v); }
static GtkWidget *combo() { return gtk_combo_box_text_new(); }
static void add(GtkWidget *c, const Str &id, const Str &text) { gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), id.c_str(), text.c_str()); }
static void pick(GtkWidget *c, const Str &id) { gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), id.c_str()); }
static Str picked(GtkWidget *c) { const char *s = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c)); return s ? s : ""; }
static int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

struct Viewer : Window {
    using Hit = std::pair<int, int>;                                    // page from 1, index of the word on it
    struct Found { int page, from, to; };
    Keep<Doc> doc;
    Str path;
    int page = 1;
    double zoom = 1, spot = 0, shown_zoom = 0;
    bool fit = true, crop = false, selecting = false, syncing = false, settling = false, full = false, ibeam = false;
    std::optional<std::array<double, 4>> sel, grip;
    std::optional<std::pair<Hit, Hit>> tsel;
    guint slides = 0, anim_id = 0;
    Strs kin;
    Strs given;                                                         // the order Photos shows its pictures in, if it opened this one
    model::Sorting sorted_by;
    Vec<Found> found;
    int at_found = -1;
    using Past = Vec<std::pair<Ref<GdkPixbuf>, bool>>;
    Past past, future;
    struct Near { Str path; int64_t when; Keep<Picture> doc; };
    Vec<Near> near;                                                     // pictures made ready beforehand, the oldest first
    Str loading;
    /* the sidebar: a row for every page or picture, made only once it is open */
    struct Rows { bool pdf; int count; Strs paths; };
    std::shared_ptr<Rows> items;
    Vec<Ref<GtkWidget>> images;
    std::set<int> todo;
    bool drawing = false;
    int watch = 0;
    struct { BigButton prev, next, left, right, crop, desk, find, mark; } b;
    /* markup: arrows, highlights and text */
    marks::Tool tool = marks::NONE;
    std::optional<marks::Mark> drawn;                      // being dragged out
    GtkWidget *markbar = nullptr, *tools[3] = {}, *thickness = nullptr, *popover = nullptr;
    Str inks[3] = { "#e02418", "#ffe838", "#e02418" };      // the colour of each tool: arrow, highlight, text
    Vec<GtkWidget *> swatches;
    bool setting = false;                                   // the buttons are being set, not clicked
    void make_markbar();
    void act_markup() { set_tool(tool ? marks::NONE : marks::ARROW); }
    void set_tool(marks::Tool t);
    marks::Mark new_mark(double x, double y);
    void place_mark(const marks::Mark &m);
    void ask_text(GdkEventButton *e);
    GtkWidget *findbar, *query, *found_label, *bar, *area, *sw, *thumbs, *thumb_sw, *side;

    Viewer(App *app, const Str &path, const Strs &given = {});
    void follow(const Strs &order);
    void destroyed() override { stop(anim_id); stop(slides); conf.unwatch(watch); doc = nullptr; todo.clear(); }
    bool pdf() const { return doc && doc->pdf(); }
    Pdf &paper() const { return static_cast<Pdf &>(*doc); }
    Picture &picture() const { return static_cast<Picture &>(*doc); }
    GtkAdjustment *vadj() const { return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw)); }
    GtkAdjustment *hadj() const { return gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(sw)); }
    void redraw() { gtk_widget_queue_draw(area); }
    bool finding() const { return gtk_revealer_get_reveal_child(GTK_REVEALER(findbar)); }
    bool side_open() const { return gtk_revealer_get_reveal_child(GTK_REVEALER(side)); }
    int place() const { auto i = std::find(kin.begin(), kin.end(), path); return i == kin.end() ? -1 : (int)(i - kin.begin()); }

    void add_actions();
    bool load(const Str &p);
    void find_kin(const Str &folder);
    void tell_document();
    void conf_changed();
    Keep<Picture> take_near(const Str &p);
    void look_ahead(const Str &was);
    void frame();
    void first_size();
    void update();
    void say(const Str &t) { set_label(bar, t); after_s(4, [me = Keep<Viewer>(this)] { me->update(); }); }

    void fitted();
    void resized();
    void scroll(double y) { spot = y / zoom; gtk_adjustment_set_value(vadj(), y); }
    void settle();
    void set_zoom(double z) { fit = false; zoom = MAX(.02, MIN(20, z)); resized(); }
    void fit_soon() { idle([me = Keep<Viewer>(this)] { me->fitted(); }); }
    void act_fit() { fit = true; gtk_widget_set_size_request(area, -1, -1); fit_soon(); }
    std::pair<int, int> offset();
    void scrolled_to();
    void draw(cairo_t *cr);
    void draw_marks(cairo_t *cr, int ox, int oy);
    std::array<int, 4> box_();

    std::pair<double, double> doc_point(double ex, double ey) { auto [ox, oy] = offset(); return { (ex - ox) / zoom, (ey - oy) / zoom }; }
    std::optional<Hit> word_at(std::pair<double, double> at, bool near = false);
    Vec<std::pair<int, const Word *>> tsel_words();
    int tsel_count() { return (int)tsel_words().size(); }
    Str tsel_text();
    void search();
    void next_found(int by);
    void show_word(int p, int i);
    void act_find();
    void close_find();

    bool press(GdkEventButton *e);
    bool can_drag_out(guint state);                        // a drag takes the picture along, not the view of it
    Str drag_file();                                       // the file that is dragged; a changed picture is written out first
    void drag_out(GdkEvent *e);
    bool motion(GdkEventMotion *e);
    bool wheel(GdkEventScroll *e);
    bool keys(GdkEventKey *e);
    void context_menu(GdkEventButton *e);

    void go_page(int p);
    void turn(int by);
    void act_go_to_page();
    void act_fullscreen();
    void act_slideshow();
    void act_sidebar() { gtk_revealer_set_reveal_child(GTK_REVEALER(side), !side_open()); sync_thumbs(); }
    void fill_thumbs();
    void rows();
    void draw_thumbs();
    void sync_thumbs();
    void thumb_chosen(GtkListBoxRow *row);

    void altered(Ref<GdkPixbuf> pb);
    void changed(GdkPixbuf *pb, bool dirty) { picture().change(pb); set_modified(dirty); sel.reset(); if (fit) fitted(); else resized(); }
    void step_back(Past &a, Past &b);
    void turned(GdkPixbufRotation r) { altered(own(gdk_pixbuf_rotate_simple(doc->pb, r))); }
    void act_black_white() { auto pb = own(gdk_pixbuf_copy(doc->pb)); gdk_pixbuf_saturate_and_pixelate(pb, pb, 0, false); altered(pb); }
    void act_crop() { if (crop && sel) { do_crop(); return; } set_tool(marks::NONE); crop = !crop; sel.reset(); update(); redraw(); }
    void do_crop();
    void act_adjust_size();
    void act_adjust_color();

    using Then = std::function<void()>;
    void write(const Str &p, Then then = nullptr, const Str &kind = "", double quality = 92, GdkPixbuf *pb = nullptr);
    void act_save(Then then = nullptr);
    void act_export(Then then = nullptr, bool keep = false);
    bool on_close() override;
    void act_copy() override;
    void act_select_all() override;
    void act_wallpaper();
    bool finder(const char *method);
    void act_trash();
    void act_print();
};

struct Preview : DocApp {
    Preview() { ident = "org.cheetah.Preview"; name = "Preview"; icon = "cheetah-preview"; blurb = "Looks at pictures and PDF documents."; help_topic = "apps"; filters = { { "Pictures and PDF", { "image/*", "application/pdf" } } }; create_doc(); }

    Items menus() override
    {
        Item f = file_menu({ { "Save", "win.save", "<Primary>s" }, { "Save As…", "win.save-as", "<Primary><Shift>s" }, { "Export…", "win.export", "<Primary><Alt>e" }, nullptr,
                             { "Show Info", "win.info", "<Primary>i" }, { "Show in Finder", "win.reveal", "<Primary><Alt>r" }, { "Set as Desktop Picture", "win.wallpaper", "<Primary><Shift>d" },
                             { "Move to Trash", "win.trash", "<Primary>BackSpace" }, nullptr, { "Print…", "win.print", "<Primary>p" } });
        f.sub.erase(f.sub.begin());
        return { f,
                 { "Edit", Items{ { "Undo", "win.undo", "<Primary>z" }, { "Redo", "win.redo", "<Primary><Shift>z" }, nullptr, { "Copy", "win.copy", "<Primary>c" }, { "Select All", "win.select-all", "<Primary>a" }, nullptr, { "Find…", "win.find", "<Primary>f" }, { "Find Next", "win.find-next", "<Primary>g" }, { "Find Previous", "win.find-previous", "<Primary><Shift>g" } } },
                 { "View", Items{ { "Sidebar", "win.sidebar", "<Primary><Alt>s" }, nullptr, { "Zoom In", "win.zoom-in", "<Primary>plus" }, { "Zoom Out", "win.zoom-out", "<Primary>minus" }, { "Actual Size", "win.actual", "<Primary>1" }, { "Fit in Window", "win.fit", "<Primary>0" }, nullptr,
                                  { "Next", "win.next" }, { "Previous", "win.previous" }, { "Go to Page…", "win.go-to-page", "<Primary>l" }, nullptr,
                                  { "Full Screen", "win.fullscreen", "<Primary><Shift>f" }, { "Slideshow", "win.slideshow", "<Primary><Alt>p" } } },
                 { "Image", Items{ { "Rotate Left", "win.rotate-left", "<Primary>Left" }, { "Rotate Right", "win.rotate-right", "<Primary>Right" }, nullptr, { "Flip Horizontal", "win.flip-h" }, { "Flip Vertical", "win.flip-v" }, nullptr,
                                   { "Crop", "win.crop", "<Primary>k" }, { "Markup", "win.markup", "<Primary><Shift>a" }, { "Adjust Size…", "win.adjust-size" }, { "Adjust Color…", "win.adjust-color" }, { "Make Black and White", "win.black-white" }, nullptr,
                                   { "Set as Desktop Picture", "win.wallpaper" } } }, WINDOW, HELP };
    }

    void actions() override { DocApp::actions(); act("open-first", [this] { open_first(); }); }
    void new_window() override { open_first(); }

    /* Nothing to show yet, so ask for a file; leave if there is none. */
    void open_first()
    {
        g_application_hold(G_APPLICATION(app));
        const char *p = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
        GtkWidget *d = files_dialog(nullptr, { .folder = p ? p : "", .filters = { filters[0], { "All Files", { "*" } } } }, [this](Strs v) { open_files(v); });
        on(d, "destroy", [this] { idle([this] { g_application_release(G_APPLICATION(app)); }); });
        gtk_window_present(GTK_WINDOW(d));
    }

    /* The pictures in the order Photos shows them, from the file it names with --order=. */
    static Strs order_from(const Strs &options)
    {
        for (auto &o : options) if (o.starts_with("--order=")) {
            try { Strs out; for (auto &p : split(read_file(o.substr(8)), View("\0", 1))) if (!p.empty()) out.push_back(p); return out; }
            catch (const Trouble &) {}
        }
        return {};
    }

    void open_files(const Strs &paths, const Strs &options = {}) override
    {
        Strs order = order_from(options);
        for (size_t i = 0; i < paths.size() && i < 20; i++) {
            if (is_dir(paths[i])) continue;
            Viewer *w = nullptr;
            for (auto *x : own_windows()) if (auto *v = dynamic_cast<Viewer *>(x); v && v->path == paths[i]) { w = v; break; }
            if (!w) {
                w = new Viewer(this, paths[i], order);
                if (!w->doc) { w->destroy(); continue; }
            } else w->follow(order);
            gtk_window_present_with_time(w->w, gtk_get_current_event_time());
        }
    }
};

Viewer::Viewer(App *a, const Str &p, const Strs &order) : Window(a, base_name(p), 640, 520), path(p), given(order)
{
    add_actions();
    Toolbar *t = add_toolbar();
    b.prev = t->tool("go-previous", "Previous", [this] { turn(-1); }); b.next = t->tool("go-next", "Next", [this] { turn(1); });
    t->space(false, true);
    t->tool("zoom-in", "Zoom In", [this] { set_zoom(zoom * 1.25); }); t->tool("zoom-out", "Zoom Out", [this] { set_zoom(zoom / 1.25); }); t->tool("zoom-fit-best", "Fit", [this] { act_fit(); }); t->tool("zoom-original", "Actual Size", [this] { set_zoom(1); });
    t->space(false, true);
    b.left = t->tool("object-rotate-left", "Left", [this] { turned(GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE); }); b.right = t->tool("object-rotate-right", "Right", [this] { turned(GDK_PIXBUF_ROTATE_CLOCKWISE); }); b.crop = t->tool("image-crop", "Crop", [this] { act_crop(); });
    b.desk = t->tool("pref-desktop", "Desktop", [this] { act_wallpaper(); }, 32, "Use this picture as the desktop picture");
    b.mark = t->tool("edit-markup", "Markup", [this] { act_markup(); }, 32, "Draw arrows, highlights and text on the picture");
    t->space(true);
    b.find = t->tool("system-search", "Search", [this] { act_find(); }); gtk_widget_set_no_show_all(b.find, true);
    t->tool("view-list", "Sidebar", [this] { act_sidebar(); });

    // find bar
    findbar = mk(GTK_TYPE_REVEALER, { { "transition-type", GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN } });
    query = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Search the text" }, { "width-chars", 26 } });
    on(query, "search-changed", [this] { search(); }); on(query, "activate", [this] { next_found(1); });
    on(query, "stop-search", [this] { close_find(); });
    found_label = label("", "aqua-small");
    GtkWidget *fb = hbox({ query, button("◀", [this] { next_found(-1); }), button("▶", [this] { next_found(1); }), found_label, nullptr, button("Done", [this] { close_find(); }) }, { .spacing = 6 });
    margins(fb, 8, 8, 4, 4);
    gtk_container_add(GTK_CONTAINER(findbar), fb);
    pack(box, findbar);

    make_markbar();
    bar = label("", "aqua-small", { .x = .5 }); style(bar, "finder-status");
    pack(box, bar);
    area = mk(GTK_TYPE_DRAWING_AREA, { { "can-focus", true } });
    gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    on(area, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
    on(area, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });
    on(area, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { return motion(e); });
    on(area, "button-release-event", [this] {
        grip.reset(); selecting = false;
        if (!drawn) return;
        marks::Mark m = *drawn;
        drawn.reset();
        if (std::hypot(m.x1 - m.x0, m.y1 - m.y0) * zoom > 4) place_mark(m); else redraw();      // a mere click draws nothing
    });
    on(area, "drag-data-get", [this](GtkWidget *, GdkDragContext *, GtkSelectionData *data) {
        Str file = drag_file();
        if (file.empty()) return;
        Str uri = uri_of(file);
        char *uris[] = { uri.data(), nullptr };
        gtk_selection_data_set_uris(data, uris);
    });
    on(area, "scroll-event", [this](GtkWidget *, GdkEventScroll *e) { return wheel(e); });
    sw = scrolled(area, { .corner = true }); style(sw, "viewer");
    on(sw, "size-allocate", [this] { if (fit) fit_soon(); });
    on(vadj(), "value-changed", [this] { if (!gone) scrolled_to(); });
    gtk_container_set_focus_vadjustment(GTK_CONTAINER(gtk_bin_get_child(GTK_BIN(sw))), gtk_adjustment_new(0, 0, 0, 0, 0, 0));       // or GTK goes to the top whenever the page gets the focus

    // sidebar: pages, or the pictures in the folder
    thumbs = mk(GTK_TYPE_LIST_BOX, { { "selection-mode", GTK_SELECTION_SINGLE }, { "activate-on-single-click", true } });
    style(thumbs, "view");
    on(thumbs, "row-selected", [this](GtkWidget *, GtkListBoxRow *row) { if (!gone) thumb_chosen(row); });
    thumb_sw = scrolled(thumbs, { .h = GTK_POLICY_NEVER }); gtk_widget_set_size_request(thumb_sw, THUMB + 44, -1);
    for (auto *x : { "value-changed", "changed" }) on(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(thumb_sw)), x, [this] { if (!gone) draw_thumbs(); });
    side = mk(GTK_TYPE_REVEALER, { { "transition-type", GTK_REVEALER_TRANSITION_TYPE_SLIDE_LEFT }, { "reveal-child", false } });
    GtkWidget *sb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); pack(sb, gtk_separator_new(GTK_ORIENTATION_VERTICAL)); pack(sb, thumb_sw, true);
    gtk_container_add(GTK_CONTAINER(side), sb);
    GtkWidget *mid = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); pack(mid, sw, true); pack(mid, side);
    pack(box, mid, true);

    takes_files(area, [a](Strs v) { static_cast<Preview *>(a)->open_files(v); });
    on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return keys(e); });
    if (!load(p)) return;
    on(w, "realize", [this] { tell_document(); }, true);
    watch = conf.watch([this] { conf_changed(); });
    first_size();
    show_all();
    gtk_widget_grab_focus(area);
}

void Viewer::add_actions()
{
    act("zoom-in", [this] { set_zoom(zoom * 1.25); }); act("zoom-out", [this] { set_zoom(zoom / 1.25); }); act("actual", [this] { set_zoom(1); }); act("fit", [this] { act_fit(); });
    act("find", [this] { act_find(); }); act("find-next", [this] { next_found(1); }); act("find-previous", [this] { next_found(-1); });
    act("next", [this] { turn(1); }); act("previous", [this] { turn(-1); }); act("go-to-page", [this] { act_go_to_page(); });
    act("fullscreen", [this] { act_fullscreen(); }); act("slideshow", [this] { act_slideshow(); }); act("sidebar", [this] { act_sidebar(); });
    act("undo", [this] { step_back(past, future); }); act("redo", [this] { step_back(future, past); });
    act("rotate-left", [this] { turned(GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE); }); act("rotate-right", [this] { turned(GDK_PIXBUF_ROTATE_CLOCKWISE); });
    act("flip-h", [this] { altered(own(gdk_pixbuf_flip(doc->pb, true))); }); act("flip-v", [this] { altered(own(gdk_pixbuf_flip(doc->pb, false))); });
    act("markup", [this] { act_markup(); }); act("black-white", [this] { act_black_white(); }); act("crop", [this] { act_crop(); }); act("adjust-size", [this] { act_adjust_size(); }); act("adjust-color", [this] { act_adjust_color(); });
    act("save", [this] { act_save(); }); act("save-as", [this] { act_export(nullptr, true); }); act("export", [this] { act_export(); });
    act("wallpaper", [this] { act_wallpaper(); }); act("trash", [this] { act_trash(); }); act("print", [this] { act_print(); });
    act("reveal", [this] { if (!finder("ShowItems")) spawn({ "cheetah-finder", "--reveal", path }); }); act("info", [this] { finder("ShowItemProperties"); });
}

/* ---- loading ---- */
bool Viewer::load(const Str &p)
{
    Keep<Doc> fresh;
    try {
        if (guess(p) == "application/pdf") fresh = Keep<Doc>(new Pdf(p));
        else { auto ready = take_near(p); fresh = ready ? Keep<Doc>(ready) : Keep<Doc>(new Picture(p)); }
    } catch (const Trouble &e) { alert(gtk_widget_get_visible(widget()) ? w : nullptr, fmt("“%s” could not be opened.", base_name(p)), e.what()); return false; }
    stop(anim_id);
    Str was = path;
    doc = fresh; path = p; page = 1; sel.reset(); crop = false; drawn.reset(); if (popover) gtk_widget_destroy(popover); if (fresh->pdf() || fresh->anim) set_tool(marks::NONE); tsel.reset(); past.clear(); future.clear();
    shown_zoom = 0;
    if (pdf() && doc->pages <= 400) paper().read_text([a = Ref<GtkWidget>(area)] { gtk_widget_queue_draw(a); });
    found.clear(); at_found = -1;
    title(base_name(p)); static_cast<Preview *>(app)->remember(p); set_modified(false); tell_document();
    Str folder = dir_name(p);
    bool same = !kin.empty() && has(kin, p);
    if (!same) find_kin(folder.empty() ? "." : folder);
    if (doc->anim) anim_id = after(picture().delay(), [this] { anim_id = 0; frame(); });
    if (fit) fitted(); else resized();
    if (pdf() || !same) fill_thumbs(); else sync_thumbs();
    if (!pdf()) look_ahead(was);
    if (finding()) { if (pdf()) search(); else close_find(); }
    update();
    return true;
}

/* On the window, for the session: it opens the document again at the next login. */
void Viewer::tell_document()
{
    GdkWindow *g = gtk_widget_get_window(widget());
    if (!g) return;                                                     // the realize handler calls again
    Str full = take(g_canonicalize_filename(path.c_str(), nullptr));
    gdk_property_change(g, gdk_atom_intern_static_string("_CHEETAH_DOCUMENT"), gdk_atom_intern_static_string("UTF8_STRING"), 8, GDK_PROP_MODE_REPLACE, (const guchar *)full.data(), (int)full.size());
}

/* The pictures beside this one: as Photos showed them, or else its folder in the order in which the Finder shows it. */
void Viewer::find_kin(const Str &folder)
{
    if (has(given, path)) { kin = given; return; }
    given.clear();
    auto &kinds = pictures::readable_types();
    sorted_by = model::sorting();
    try { kin = model::files_in(folder, [&](const Str &n) { return !n.starts_with(".") && kinds.contains(guess(n)); }); }
    catch (const Trouble &) { kin = { path }; }
}

/* Opened again, from Photos or from somewhere else: previous and next go by where it came from. */
void Viewer::follow(const Strs &order)
{
    if (!doc || pdf() || order == given) return;
    given = order;
    Str folder = dir_name(path);
    find_kin(folder.empty() ? "." : folder);
    fill_thumbs(); look_ahead(path); update();
}

/* The Finder sorts differently now, and so do we. */
void Viewer::conf_changed()
{
    auto now = model::sorting();
    if (!doc || (sorted_by.by == now.by && sorted_by.reversed == now.reversed)) return;
    Str folder = dir_name(path);
    find_kin(folder.empty() ? "." : folder);
    if (!pdf()) { fill_thumbs(); look_ahead(path); }
    update();
}

/* A picture made ready beforehand, unless the file has changed since. */
Keep<Picture> Viewer::take_near(const Str &p)
{
    for (size_t i = 0; i < near.size(); i++) if (near[i].path == p) {
        Near n = near[i];
        near.erase(near.begin() + i);
        return n.when == changed_at(p) ? n.doc : nullptr;
    }
    return nullptr;
}

/* Open the next picture in the background, so that leafing through a folder does not wait. */
void Viewer::look_ahead(const Str &was)
{
    int n = place(), count = (int)kin.size();
    if (count < 2 || n < 0) return;
    int by = was == kin[(n + 1) % count] && count > 2 ? -1 : 1;
    Str p = kin[(n + by + count) % count];
    for (auto &x : near) if (x.path == p) return;
    if (!loading.empty()) return;
    loading = p;
    thread([me = Keep<Viewer>(this), p] {
        Near got{ p, -1, nullptr };
        int w = 0, h = 0;
        try {
            gdk_pixbuf_get_file_info(p.c_str(), &w, &h);
            if (0 < (double)w * h && (double)w * h <= 50e6 && (got.when = changed_at(p)) >= 0) got.doc = new Picture(p);
        } catch (const Trouble &) {}
        idle([me, got] {
            me->loading = "";
            if (me->doc && got.doc && !got.doc->anim) { me->near.push_back(got); while (me->near.size() > 2) me->near.erase(me->near.begin()); }
        });
    });
}

void Viewer::frame()
{
    if (!doc || !doc->anim) return;
    picture().next(); redraw();
    anim_id = after(picture().delay(), [this] { anim_id = 0; frame(); });
}

void Viewer::first_size()
{
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *m = gdk_display_get_primary_monitor(d);
    GdkRectangle a;
    gdk_monitor_get_workarea(m ? m : gdk_display_get_monitor(d, 0), &a);
    Size s = pdf() ? paper().sizes[0] : doc->size;
    double k = std::min({ 1., (a.width * .8) / s.w, (a.height * .8 - 110) / s.h });
    gtk_window_resize(w, (int)MAX(480, s.w * k + 18), (int)MAX(320, s.h * k + 95));
}

void Viewer::update()
{
    if (!doc) return;
    bool p = pdf();
    gtk_widget_set_sensitive(b.prev, p ? page > 1 : kin.size() > 1); gtk_widget_set_sensitive(b.next, p ? page < doc->pages : kin.size() > 1);
    for (auto *x : { &b.left, &b.right, &b.crop, &b.desk, &b.mark }) gtk_widget_set_sensitive(*x, !p);
    show(b.find, p);
    for (auto *n : { "rotate-left", "rotate-right", "flip-h", "flip-v", "crop", "save", "save-as", "wallpaper", "adjust-size", "adjust-color", "black-white", "markup" }) enable(n, !p);
    enable("undo", !past.empty()); enable("redo", !future.empty());
    for (auto *n : { "find", "find-next", "find-previous", "go-to-page" }) enable(n, p);
    Str z = fmt("%d%%", nearest(zoom * 100));
    if (p) {
        Str extra;
        if (tsel) extra = fmt(" — %d words selected", tsel_count());
        else if (!found.empty()) extra = fmt(" — %d found", found.size());
        set_label(bar, fmt("Page %d of %d — %s%s", page, doc->pages, z, extra));
    } else if (tool) set_label(bar, tool == marks::TEXT ? "Click where the text should start. Escape ends markup." : tool == marks::HIGHLIGHT ? "Drag over what to highlight. Escape ends markup." : "Drag from the tail of the arrow to its point. Escape ends markup.");
    else if (crop) set_label(bar, "Drag over the part to keep, then press Return. Escape cancels.");
    else {
        int64_t n = file_size(path);
        int at = place();
        set_label(bar, fmt("%d × %d pixels, %s — %s%s", doc->size.w, doc->size.h, n < 0 ? "?" : human_size((double)n), z, at >= 0 && kin.size() > 1 ? fmt(" — %d of %d", at + 1, kin.size()) : Str()));
    }
}

/* ---- size on screen ---- */
void Viewer::fitted()
{
    if (!doc) return;
    GtkAllocation a;
    gtk_widget_get_allocation(sw, &a);
    if (a.width < 40) return;                                           // not laid out yet
    Size s = pdf() ? paper().sizes[page - 1] : doc->size;
    if (pdf()) s.w = paper().width;
    double z = MAX(.01, MIN((a.width - 18) / s.w, (a.height - 4) / s.h));
    if (!full && !pdf() && !picture().svg) z = MIN(z, 1);
    if (std::fabs(z - zoom) > .001) zoom = z;
    resized();
}

void Viewer::resized()
{
    int W = (int)(doc->size.w * zoom), H = (int)(doc->size.h * zoom);
    if (pdf()) gtk_widget_set_size_request(area, W, H);
    else gtk_widget_set_size_request(area, fit ? -1 : W, fit ? -1 : H);
    if (pdf() && std::fabs(zoom - shown_zoom) > 1e-4) {                 // keep the same lines in view at the new size
        if (!settling) { spot = shown_zoom ? gtk_adjustment_get_value(vadj()) / shown_zoom : 0; settling = syncing = true; idle([me = Keep<Viewer>(this)] { me->settle(); }); }
        shown_zoom = zoom;
    }
    redraw(); update();
}

/* The document has its new size: go back to where one was reading. */
void Viewer::settle()
{
    settling = false;
    if (doc) { gtk_adjustment_set_value(vadj(), spot * zoom); syncing = false; scrolled_to(); }
}

std::pair<int, int> Viewer::offset()
{
    double W = doc->size.w * zoom, H = doc->size.h * zoom, high = MIN(gtk_widget_get_allocated_height(area), MAX(H, gtk_adjustment_get_page_size(vadj())));           // a new size takes a moment to arrive
    return { (int)MAX(0, nearest((gtk_widget_get_allocated_width(area) - W) / 2)), (int)MAX(0, nearest((high - H) / 2)) };
}

void Viewer::scrolled_to()
{
    if (!pdf() || syncing || gtk_widget_get_allocated_width(sw) < 40) return;
    int p = paper().page_at((gtk_adjustment_get_value(vadj()) + gtk_adjustment_get_page_size(vadj()) / 3 - offset().second) / zoom);
    if (p != page) { page = p; update(); sync_thumbs(); }
}

void Viewer::draw(cairo_t *cr)
{
    if (full) cairo_set_source_rgb(cr, 0, 0, 0); else if (dark()) cairo_set_source_rgb(cr, .16, .165, .18); else cairo_set_source_rgb(cr, .86, .87, .89);
    cairo_paint(cr);
    if (!doc) return;
    auto [ox, oy] = offset();
    double dw = doc->size.w * zoom, dh = doc->size.h * zoom;
    if (!full && !pdf()) { cairo_set_source_rgba(cr, 0, 0, 0, .25); cairo_rectangle(cr, ox + 2, oy + 3, dw, dh); cairo_fill(cr); }
    if (doc->pb && gdk_pixbuf_get_has_alpha(doc->pb)) {
        cairo_save(cr); cairo_rectangle(cr, ox, oy, dw, dh); cairo_clip(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr); cairo_set_source_rgb(cr, .88, .88, .88);
        GdkRectangle c = {};
        if (gdk_cairo_get_clip_rectangle(cr, &c))
            for (int y = floor_div(c.y - oy, 8) * 8 + oy; y < c.y + c.height; y += 8)
                for (int x = floor_div(c.x - ox, 16) * 16 + ox + (floor_div(y - oy, 8) & 1) * 8; x < c.x + c.width; x += 16) cairo_rectangle(cr, x, y, 8, 8);
        cairo_fill(cr); cairo_restore(cr);
    }
    cairo_save(cr); cairo_translate(cr, ox, oy); doc->paint(cr, page, zoom, [a = Ref<GtkWidget>(area)] { gtk_widget_queue_draw(a); }); cairo_restore(cr);
    if (pdf()) draw_marks(cr, ox, oy);
    if (drawn) { cairo_save(cr); cairo_translate(cr, ox, oy); cairo_scale(cr, zoom, zoom); cairo_rectangle(cr, 0, 0, doc->size.w, doc->size.h); cairo_clip(cr); marks::paint(cr, *drawn); cairo_restore(cr); }
    if (crop && sel) {
        auto [x0, y0, x1, y1] = box_();
        double z = zoom;
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD); cairo_set_source_rgba(cr, 0, 0, 0, .5);
        cairo_rectangle(cr, ox, oy, dw, dh); cairo_rectangle(cr, ox + x0 * z, oy + y0 * z, (x1 - x0) * z, (y1 - y0) * z); cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, ox + x0 * z + .5, oy + y0 * z + .5, (x1 - x0) * z, (y1 - y0) * z); cairo_stroke(cr);
    }
}

/* Found words in yellow, the current one in orange, selected text in blue. */
void Viewer::draw_marks(cairo_t *cr, int ox, int oy)
{
    Pdf &d = paper();
    double z = zoom, x0, y0, x1, y1;
    if (!d.words) return;
    cairo_clip_extents(cr, &x0, &y0, &x1, &y1);
    int first = d.page_at((y0 - oy) / z - GAP), last = d.page_at((y1 - oy) / z);
    auto mark = [&](int p, int i, double r, double g, double b) {
        Box at = d.rect(p);
        auto &t = (*d.words)[p - 1][i];
        cairo_set_source_rgba(cr, r, g, b, 1); cairo_rectangle(cr, ox + (at.x + t.x0) * z - 1, oy + (at.y + t.y0) * z - 1, (t.x1 - t.x0) * z + 2, (t.y1 - t.y0) * z + 2); cairo_fill(cr);
    };
    cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY);
    for (int k = 0; k < (int)found.size(); k++) {
        auto &f = found[k];
        if (first <= f.page && f.page <= last) for (int i = f.from; i <= f.to; i++) { if (k == at_found) mark(f.page, i, 1, .55, .1); else mark(f.page, i, 1, .93, .25); }
    }
    if (tsel) {
        auto [a, b] = std::minmax(tsel->first, tsel->second);
        for (int p = MAX(a.first, first); p <= MIN(b.first, last); p++) {
            int hi = p == b.first ? b.second : (int)(*d.words)[p - 1].size() - 1;
            for (int i = p == a.first ? a.second : 0; i <= hi; i++) mark(p, i, .62, .78, 1);
        }
    }
    cairo_restore(cr);
}

std::array<int, 4> Viewer::box_()
{
    auto [x0, y0, x1, y1] = *sel;
    return { MAX(0, (int)MIN(x0, x1)), MAX(0, (int)MIN(y0, y1)), MIN((int)doc->size.w, (int)std::ceil(MAX(x0, x1))), MIN((int)doc->size.h, (int)std::ceil(MAX(y0, y1))) };
}

/* ---- PDF text ---- */
/* The word at a document point; with near, the closest one on that page. */
std::optional<Viewer::Hit> Viewer::word_at(std::pair<double, double> at, bool near)
{
    Pdf &d = paper();
    if (!d.words) return {};
    int p = d.page_at(at.second), best = 0;
    Box r = d.rect(p);
    double lx = at.first - r.x, ly = at.second - r.y, least = INFINITY;
    auto &ws = (*d.words)[p - 1];
    for (int i = 0; i < (int)ws.size(); i++) if (ws[i].x0 - 2 <= lx && lx <= ws[i].x1 + 2 && ws[i].y0 - 2 <= ly && ly <= ws[i].y1 + 2) return Hit{ p, i };
    if (!near || ws.empty()) return {};
    for (int i = 0; i < (int)ws.size(); i++) {
        double far = std::max({ 0., ws[i].y0 - ly, ly - ws[i].y1 }) * 4 + std::max({ 0., ws[i].x0 - lx, lx - ws[i].x1 });
        if (far < least) { least = far; best = i; }
    }
    return Hit{ p, best };
}

Vec<std::pair<int, const Word *>> Viewer::tsel_words()
{
    Vec<std::pair<int, const Word *>> out;
    if (!tsel || !paper().words) return out;
    auto [a, b] = std::minmax(tsel->first, tsel->second);
    for (int p = a.first; p <= b.first; p++) {
        auto &ws = (*paper().words)[p - 1];
        int hi = p == b.first ? b.second : (int)ws.size() - 1;
        for (int i = p == a.first ? a.second : 0; i <= hi; i++) out.emplace_back(p, &ws[i]);
    }
    return out;
}

Str Viewer::tsel_text()
{
    Str out;
    const Word *last = nullptr;
    int on = 0;
    for (auto &[p, t] : tsel_words()) {
        if (last) out += p != on ? "\n\n" : t->line != last->line ? "\n" : " ";
        out += t->text; last = t; on = p;
    }
    return out;
}

void Viewer::search()
{
    if (!pdf()) return;
    Str q = join(" ", words_of(lower(entry_text(query))));
    found.clear(); at_found = -1;
    if (q.empty()) { set_label(found_label, ""); redraw(); update(); return; }
    if (!paper().words) {
        set_label(found_label, "Reading the text…");
        paper().read_text([me = Keep<Viewer>(this)] { if (!me->gone) me->search(); }); return;
    }
    bool any = false;
    int n = 0;
    for (auto &ws : *paper().words) {
        n++; any |= !ws.empty();
        Vec<size_t> starts;
        Str all;
        for (auto &t : ws) { if (!starts.empty()) all += ' '; starts.push_back(all.size()); all += lower(t.text); }
        auto word = [&](size_t at) { return (int)(std::upper_bound(starts.begin(), starts.end(), at) - starts.begin()) - 1; };
        for (size_t i = all.find(q); i != Str::npos; i = all.find(q, i + 1)) found.push_back({ n, word(i), word(i + q.size() - 1) });
    }
    if (!any) set_label(found_label, "This document has no text to search.");
    else if (found.empty()) set_label(found_label, "Not found");
    else {
        int here = 0;
        for (int k = 0; k < (int)found.size(); k++) if (found[k].page >= page) { here = k; break; }
        at_found = here - 1; next_found(1); return;
    }
    redraw(); update();
}

void Viewer::next_found(int by)
{
    if (found.empty()) return;
    int n = (int)found.size();
    at_found = ((at_found + by) % n + n) % n;
    set_label(found_label, fmt("%d of %d", at_found + 1, n));
    show_word(found[at_found].page, found[at_found].from);
    redraw(); update();
}

void Viewer::show_word(int p, int i)
{
    Box r = paper().rect(p);
    Word t = (*paper().words)[p - 1][i];
    auto [ox, oy] = offset();
    auto *v = vadj(), *h = hadj();
    double y = oy + (r.y + t.y0) * zoom, top = gtk_adjustment_get_value(v), high = gtk_adjustment_get_page_size(v);
    if (!(top + 20 < y && y < top + high - 40)) scroll(MAX(0, y - high / 3));
    double x = ox + (r.x + t.x0) * zoom, left = gtk_adjustment_get_value(h), wide = gtk_adjustment_get_page_size(h);
    if (!(left < x && x < left + wide - 40)) gtk_adjustment_set_value(h, MAX(0, x - wide / 3));
}

void Viewer::act_find()
{
    if (!pdf()) return;
    gtk_revealer_set_reveal_child(GTK_REVEALER(findbar), true); gtk_widget_grab_focus(query);
    paper().read_text([] {});
}

void Viewer::close_find()
{
    gtk_revealer_set_reveal_child(GTK_REVEALER(findbar), false); found.clear(); at_found = -1;
    redraw(); gtk_widget_grab_focus(area); update();
}

/* ---- pointer: pan, select text, or choose what to keep ---- */
bool Viewer::press(GdkEventButton *e)
{
    gtk_widget_grab_focus(area);
    if (e->button == 3) { context_menu(e); return true; }
    if (e->button == 8 || e->button == 9) { turn(e->button == 8 ? -1 : 1); return true; }
    if (e->button != 1) return false;
    if (tool && !pdf()) {
        if (e->type != GDK_BUTTON_PRESS) return true;
        if (tool == marks::TEXT) ask_text(e);
        else { auto [x, y] = doc_point(e->x, e->y); drawn = new_mark(x, y); }
        return true;
    }
    if (pdf() && paper().words) {
        auto hit = word_at(doc_point(e->x, e->y));
        if (e->type == GDK_2BUTTON_PRESS && hit) { tsel = { *hit, *hit }; redraw(); update(); return true; }
        if (e->type == GDK_3BUTTON_PRESS && hit) {
            auto &ws = (*paper().words)[hit->first - 1];
            int line = ws[hit->second].line, first = -1, last = -1;
            for (int i = 0; i < (int)ws.size(); i++) if (ws[i].line == line) { if (first < 0) first = i; last = i; }
            tsel = { { hit->first, first }, { hit->first, last } }; redraw(); update(); return true;
        }
        if (hit && e->type == GDK_BUTTON_PRESS) { tsel = { *hit, *hit }; selecting = true; redraw(); return true; }
    }
    if (tsel) { tsel.reset(); redraw(); update(); }
    if (e->type == GDK_2BUTTON_PRESS && !crop) { act_fullscreen(); return true; }
    if (crop) { auto [x, y] = doc_point(e->x, e->y); sel = { x, y, x, y }; }
    else grip = { e->x_root, e->y_root, gtk_adjustment_get_value(hadj()), gtk_adjustment_get_value(vadj()) };
    if (pdf()) paper().read_text([] {});
    return true;
}

/* Dragging a picture that is all in view takes it away, to the desktop or into a window that accepts files. One too
 * large for the window is moved about by dragging, so there Ctrl takes it away. PDF pages are for selecting text. */
bool Viewer::can_drag_out(guint state)
{
    if (!doc || pdf() || crop) return false;
    auto fits = [](GtkAdjustment *a) { return gtk_adjustment_get_upper(a) <= gtk_adjustment_get_page_size(a) + 1; };
    return (state & GDK_CONTROL_MASK) || (fits(hadj()) && fits(vadj()));
}

Str Viewer::drag_file()
{
    if (!doc->edits) return path;
    Str folder = path_join(user_cache(), "cheetah", "drag"), name = base_name(path);
    if (auto dot = name.rfind('.'); dot != Str::npos && dot) name.resize(dot);
    Str to = path_join(folder, name + ".png");
    Err e;
    try { make_dirs(folder); } catch (const Trouble &) { return ""; }
    return gdk_pixbuf_save(doc->pb, to.c_str(), "png", &e, nullptr) ? to : Str();
}

void Viewer::drag_out(GdkEvent *e)
{
    static const GtkTargetEntry t[] = { { (char *)"text/uri-list", 0, 0 } };
    auto list = gtk_target_list_new(t, 1);
    GdkDragContext *c = gtk_drag_begin_with_coordinates(area, list, GDK_ACTION_COPY, 1, e, -1, -1);        // a copy: the original stays
    gtk_target_list_unref(list);
    if (!c || !doc->pb) return;
    double k = 128.0 / std::max({ 128, gdk_pixbuf_get_width(doc->pb), gdk_pixbuf_get_height(doc->pb) });
    auto small = own(gdk_pixbuf_scale_simple(doc->pb, std::max(1, (int)(gdk_pixbuf_get_width(doc->pb) * k)), std::max(1, (int)(gdk_pixbuf_get_height(doc->pb) * k)), GDK_INTERP_BILINEAR));
    gtk_drag_set_icon_pixbuf(c, small, gdk_pixbuf_get_width(small) / 2, gdk_pixbuf_get_height(small) / 2);
}

bool Viewer::motion(GdkEventMotion *e)
{
    if (!(e->state & GDK_BUTTON1_MASK)) {
        if (pdf() && paper().words) {
            bool over = (bool)word_at(doc_point(e->x, e->y));
            if (over != ibeam) {
                ibeam = over;
                auto c = own(over ? gdk_cursor_new_from_name(gtk_widget_get_display(widget()), "text") : nullptr);
                gdk_window_set_cursor(gtk_widget_get_window(area), c);
            }
        }
        return false;
    }
    if (drawn) { auto [x, y] = doc_point(e->x, e->y); drawn->x1 = x; drawn->y1 = y; redraw(); return true; }
    if (selecting) {
        auto hit = word_at(doc_point(e->x, e->y), true);
        if (hit && tsel && *hit != tsel->second) { tsel->second = *hit; redraw(); update(); }
    } else if (crop && sel) { auto [x, y] = doc_point(e->x, e->y); (*sel)[2] = x; (*sel)[3] = y; redraw(); }
    else if (grip && can_drag_out(e->state)) {
        auto [x, y, h, v] = *grip;
        if (gtk_drag_check_threshold(area, (int)x, (int)y, (int)e->x_root, (int)e->y_root)) { grip.reset(); drag_out((GdkEvent *)e); }
    }
    else if (grip) {
        auto [x, y, h, v] = *grip;
        gtk_adjustment_set_value(hadj(), h + x - e->x_root); gtk_adjustment_set_value(vadj(), v + y - e->y_root);
    }
    return true;
}

bool Viewer::wheel(GdkEventScroll *e)
{
    double dy = e->direction == GDK_SCROLL_SMOOTH ? e->delta_y : e->direction == GDK_SCROLL_UP ? -1 : e->direction == GDK_SCROLL_DOWN ? 1 : 0;
    if (e->state & GDK_CONTROL_MASK) { set_zoom(zoom * std::pow(1.15, -dy)); return true; }
    return false;
}

bool Viewer::keys(GdkEventKey *e)
{
    Str k = key_name(e->keyval);
    if (e->state & gtk_accelerator_get_default_mod_mask() & ~GDK_SHIFT_MASK) return false;
    if (gtk_widget_has_focus(query)) return false;
    if (popover) return false;
    if (k == "Escape") {
        if (tool) set_tool(marks::NONE);
        else if (crop) { crop = false; sel.reset(); update(); redraw(); }
        else if (finding()) close_find();
        else if (tsel) { tsel.reset(); redraw(); update(); }
        else if (full) act_fullscreen();
        return true;
    }
    if ((k == "Return" || k == "KP_Enter") && crop) { do_crop(); return true; }
    if (pdf() && (k == "Up" || k == "Down" || k == "space")) {
        double step = gtk_adjustment_get_page_size(vadj()) * (k == "space" ? .9 : .1);
        gtk_adjustment_set_value(vadj(), gtk_adjustment_get_value(vadj()) + (k == "Up" ? -step : step)); return true;
    }
    if (k == "Left" || k == "Page_Up" || k == "BackSpace") turn(-1);
    else if (k == "Right" || k == "Page_Down" || k == "space") turn(1);
    else if (k == "plus" || k == "equal" || k == "KP_Add") set_zoom(zoom * 1.25);
    else if (k == "minus" || k == "KP_Subtract") set_zoom(zoom / 1.25);
    else if (k == "0") act_fit();
    else if (k == "1") set_zoom(1);
    else if (k == "f" || k == "F11") act_fullscreen();
    else if (k == "Home") { if (pdf()) go_page(1); }
    else if (k == "End") { if (pdf()) go_page(doc->pages); }
    else return false;
    return true;
}

void Viewer::context_menu(GdkEventButton *e)
{
    Items rows{ { "Copy", "win.copy" } };
    if (pdf()) rows = rows + Items{ { "Select All", "win.select-all" }, { "Find…", "win.find" }, { "Go to Page…", "win.go-to-page" } };
    else rows = rows + Items{ nullptr, { "Set as Desktop Picture", "win.wallpaper" }, nullptr, { "Rotate Left", "win.rotate-left" }, { "Rotate Right", "win.rotate-right" }, { "Adjust Size…", "win.adjust-size" }, { "Adjust Color…", "win.adjust-color" } };
    rows = rows + Items{ nullptr, { "Export…", "win.export" }, { "Show in Finder", "win.reveal" }, { "Show Info", "win.info" } };
    if (!pdf()) rows = rows + Items{ nullptr, { "Move to Trash", "win.trash" } };
    popup(widget(), rows, e);
}

/* ---- moving about ---- */
void Viewer::go_page(int p)
{
    p = MAX(1, MIN(doc->pages, p));
    int oy = offset().second;
    page = p;
    syncing = true;
    scroll(oy + paper().tops[p - 1] * zoom - (p > 1 ? 6 : 0));
    syncing = settling;
    update(); sync_thumbs();
}

void Viewer::turn(int by)
{
    if (pdf()) { go_page(page + by); return; }
    int count = (int)kin.size();
    if (count < 2 || (modified && on_close())) return;
    int n = MAX(0, place());
    fit = true; gtk_widget_set_size_request(area, -1, -1);
    for (int k = 1; k < count; k++) {
        Str p = kin[((n + by * k) % count + count) % count];
        if (exists(p)) { load(p); break; }
    }
}

void Viewer::act_go_to_page()
{
    if (!pdf()) return;
    GtkWidget *s = gtk_spin_button_new_with_range(1, doc->pages, 1); put(s, page); gtk_entry_set_activates_default(GTK_ENTRY(s), true);
    alert(this, "Go to page:", "", { .buttons = { "Cancel", "Go" }, .icon = "cheetah-preview", .extra = s }, [me = Keep<Viewer>(this), s](Str b) { if (b == "Go") me->go_page((int)value(s)); }); gtk_widget_grab_focus(s);
}

void Viewer::act_fullscreen()
{
    full = !full;
    show(toolbar->w, !full); show(bar, !full);
    if (full) gtk_revealer_set_reveal_child(GTK_REVEALER(side), false);
    if (full) gtk_window_fullscreen(w); else gtk_window_unfullscreen(w);
    if (!full && slides) act_slideshow();
    act_fit();
}

void Viewer::act_slideshow()
{
    if (slides) { stop(slides); return; }
    if (!full) act_fullscreen();
    slides = after_s(4, [this] { Keep<Viewer> me(this); turn(1); return !gone; });
}

/* ---- the sidebar ---- */
void Viewer::fill_thumbs()
{
    items = nullptr; todo.clear();
    clear(thumbs);
    if (side_open()) sync_thumbs();
}

void Viewer::rows()
{
    if (items) return;
    items = std::make_shared<Rows>();
    items->pdf = pdf();
    if (!pdf()) items->paths.assign(kin.begin(), kin.begin() + MIN(600, kin.size()));
    items->count = pdf() ? MIN(doc->pages, 1000) : (int)items->paths.size();
    images.clear();
    for (int i = 0; i < items->count; i++) {
        GtkWidget *im = gtk_image_new(); gtk_widget_set_size_request(im, THUMB, pdf() ? (int)(THUMB * 1.3) : THUMB);
        GtkWidget *l = mk(GTK_TYPE_LABEL, { { "label", pdf() ? std::to_string(i + 1) : base_name(items->paths[i]) }, { "ellipsize", PANGO_ELLIPSIZE_MIDDLE }, { "max-width-chars", 16 } }); style(l, "aqua-small");
        GtkWidget *row = gtk_list_box_row_new(); gtk_container_add(GTK_CONTAINER(row), vbox({ im, l }, { .spacing = 3, .margin = 6 }));
        gtk_container_add(GTK_CONTAINER(thumbs), row); images.emplace_back(im); todo.insert(i);
    }
    gtk_widget_show_all(thumbs);
}

/* The small pictures in view and just below, one after another in the background. */
void Viewer::draw_thumbs()
{
    if (drawing || todo.empty() || !side_open()) return;
    auto *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(thumb_sw));
    double top = gtk_adjustment_get_value(a), all = gtk_adjustment_get_upper(a), high = gtk_adjustment_get_page_size(a);
    int n = items->count;
    if ((all <= high * 1.01 && n > 20) || all == 0) return;             // not laid out yet
    int first = (int)(top / all * n), last = (int)((top + 1.5 * high) / all * n) + 1;
    auto i = todo.lower_bound(first);
    if (i == todo.end() || *i > last) return;
    int k = *i;
    todo.erase(i); drawing = true;
    thread([me = Keep<Viewer>(this), rows = items, k, doc = path] {
        Ref<GdkPixbuf> pb;
        try {
            if (rows->pdf) pb = pdf_page(doc, k + 1, { "-scale-to", std::to_string(THUMB) });
            else if ((pb = own(gdk_pixbuf_new_from_file_at_scale(rows->paths[k].c_str(), THUMB, THUMB, true, nullptr)))) pb = own(gdk_pixbuf_apply_embedded_orientation(pb));
        } catch (const Trouble &) {}
        idle([me, rows, k, pb] {
            me->drawing = false;
            if (me->gone) return;
            if (pb && rows == me->items) gtk_image_set_from_pixbuf(GTK_IMAGE(me->images[k].p), pb);
            me->draw_thumbs();
        });
    });
}

void Viewer::sync_thumbs()
{
    if (!side_open() || !doc) return;
    rows(); idle([me = Keep<Viewer>(this)] { if (!me->gone) me->draw_thumbs(); });
    int k = page - 1;
    if (!pdf()) { auto i = std::find(items->paths.begin(), items->paths.end(), path); k = i == items->paths.end() ? -1 : (int)(i - items->paths.begin()); }
    GtkListBoxRow *row = k >= 0 && k < items->count ? gtk_list_box_get_row_at_index(GTK_LIST_BOX(thumbs), k) : nullptr;
    if (!row || gtk_list_box_get_selected_row(GTK_LIST_BOX(thumbs)) == row) return;
    syncing = true; gtk_list_box_select_row(GTK_LIST_BOX(thumbs), row); syncing = false;
    GtkAllocation a;
    gtk_widget_get_allocation(GTK_WIDGET(row), &a);
    auto *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(thumb_sw));
    double v = gtk_adjustment_get_value(adj);
    if (a.height > 1 && !(v <= a.y && a.y <= v + gtk_adjustment_get_page_size(adj) - a.height)) gtk_adjustment_set_value(adj, a.y);
}

void Viewer::thumb_chosen(GtkListBoxRow *row)
{
    if (syncing || !row || !items) return;
    int k = gtk_list_box_row_get_index(row);
    if (k < 0 || k >= items->count) return;
    if (pdf()) go_page(k + 1);
    else if (Str p = items->paths[k]; p != path) {
        if (modified && on_close()) return;
        fit = true; gtk_widget_set_size_request(area, -1, -1); load(p);
    }
}

/* ---- changes ---- */
void Viewer::altered(Ref<GdkPixbuf> pb)
{
    if (!pb) return;
    past.emplace_back(doc->pb, modified);
    if (past.size() > 12) past.erase(past.begin(), past.end() - 12);
    future.clear();
    changed(pb, true);
}

void Viewer::step_back(Past &a, Past &b)
{
    if (a.empty()) return;
    auto last = a.back();
    a.pop_back(); b.emplace_back(doc->pb, modified); changed(last.first, last.second);
}

/* ---- markup ---- */
void Viewer::make_markbar()
{
    markbar = mk(GTK_TYPE_REVEALER, { { "transition-type", GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN } });
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    static const char *const NAMES[] = { "Arrow", "Highlight", "Text" };
    for (int k = 0; k < 3; k++) {
        tools[k] = gtk_toggle_button_new_with_label(NAMES[k]);
        on(tools[k], "clicked", [this, k] { if (setting) return; if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(tools[k]))) set_tool(marks::Tool(k + 1)); else if (tool == k + 1) set_tool(marks::Tool(k + 1)); });
        pack(row, tools[k]);
    }
    GtkWidget *colours = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    margins(colours, 10, 10, -1, -1);
    static const std::pair<const char *, const char *> INKS[] = { { "#e02418", "Red" }, { "#ffe838", "Yellow" }, { "#38b838", "Green" }, { "#2468e0", "Blue" }, { "#101010", "Black" }, { "#ffffff", "White" } };
    for (auto &[ink, name] : INKS) {
        GtkWidget *s = gtk_toggle_button_new(), *dot = gtk_drawing_area_new();
        gtk_widget_set_size_request(dot, 14, 14);
        on(dot, "draw", [ink = ink](GtkWidget *, cairo_t *cr) { rgb(cr, hex(ink)); cairo_arc(cr, 7, 7, 6.5, 0, 2 * G_PI); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0, 0, 0, .45); cairo_set_line_width(cr, 1); cairo_stroke(cr); });
        gtk_container_add(GTK_CONTAINER(s), dot);
        gtk_widget_set_tooltip_text(s, name);
        on(s, "clicked", [this, ink = ink] { if (setting) return; if (tool) inks[tool - 1] = ink; set_tool(tool); });
        g_object_set_data(G_OBJECT(s), "ink", (gpointer)ink);
        swatches.push_back(s);
        pack(colours, s);
    }
    pack(row, colours);
    thickness = combo();
    add(thickness, "1", "Fine"); add(thickness, "2", "Medium"); add(thickness, "4", "Bold");
    pick(thickness, "2");
    pack(row, thickness);
    pack_end(row, button("Done", [this] { set_tool(marks::NONE); }));
    margins(row, 8, 8, 4, 4);
    gtk_container_add(GTK_CONTAINER(markbar), row);
    pack(box, markbar);
}

/* Also used to make the buttons show the tool and its colour again. */
void Viewer::set_tool(marks::Tool t)
{
    if (setting || !markbar) return;
    if (t && (!doc || pdf() || doc->anim)) { if (doc && doc->anim) say("Moving pictures cannot be marked."); t = marks::NONE; }
    setting = true;
    if (t) { crop = false; sel.reset(); }
    tool = t; drawn.reset();
    for (int k = 0; k < 3; k++) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tools[k]), t == k + 1);
    for (auto *s : swatches) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s), t && inks[t - 1] == (const char *)g_object_get_data(G_OBJECT(s), "ink"));
    setting = false;
    gtk_revealer_set_reveal_child(GTK_REVEALER(markbar), t != marks::NONE);
    if (GdkWindow *g = gtk_widget_get_window(area)) {
        auto c = own(t ? gdk_cursor_new_from_name(gtk_widget_get_display(widget()), t == marks::TEXT ? "text" : "crosshair") : nullptr);
        gdk_window_set_cursor(g, c);
    }
    update(); redraw();
}

/* Sized for the picture, so that it looks the same on a small one and a large one. */
marks::Mark Viewer::new_mark(double x, double y)
{
    double unit = MAX(1.5, MIN(doc->size.w, doc->size.h) / 200);
    return { tool, x, y, x, y, hex(inks[tool - 1]), unit * atoi(picked(thickness).c_str()), "" };
}

void Viewer::place_mark(const marks::Mark &m)
{
    if (auto pb = marks::marked(doc->pb, m)) altered(pb); else say("This picture is too large to draw on.");
}

void Viewer::ask_text(GdkEventButton *e)
{
    if (popover) gtk_widget_destroy(popover);
    auto [x, y] = doc_point(e->x, e->y);
    marks::Mark m = new_mark(x, y);
    popover = gtk_popover_new(area);
    GdkRectangle at{ (int)e->x, (int)e->y, 1, 1 };
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &at);
    GtkWidget *entry = mk(GTK_TYPE_ENTRY, { { "placeholder-text", "Type, then press Return" }, { "width-chars", 26 } });
    margins(entry, 6, 6, 6, 6);
    gtk_container_add(GTK_CONTAINER(popover), entry);
    on(entry, "activate", [this, m, entry] {
        marks::Mark done = m;
        done.text = entry_text(entry);
        gtk_widget_destroy(popover);
        if (!done.text.empty()) place_mark(done);
    });
    on(popover, "closed", [this](GtkWidget *p) { idle([me = Keep<Viewer>(this), p = Ref<GtkWidget>(p)] { if (me->popover == p.p) gtk_widget_destroy(me->popover); }); });
    on(popover, "destroy", [this](GtkWidget *p) { if (popover == p) popover = nullptr; });
    gtk_widget_show_all(popover);
    gtk_widget_grab_focus(entry);
}

void Viewer::do_crop()
{
    if (sel) {
        auto [x0, y0, x1, y1] = box_();
        if (x1 - x0 > 1 && y1 - y0 > 1) { crop = false; altered(own(gdk_pixbuf_copy(own(gdk_pixbuf_new_subpixbuf(doc->pb, x0, y0, x1 - x0, y1 - y0))))); return; }
    }
    crop = false; sel.reset(); update(); redraw();
}

void Viewer::act_adjust_size()
{
    if (pdf()) return;
    int w0 = gdk_pixbuf_get_width(doc->pb), h0 = gdk_pixbuf_get_height(doc->pb);
    GtkWidget *ws = gtk_spin_button_new_with_range(1, 30000, 1), *hs = gtk_spin_button_new_with_range(1, 30000, 1);
    put(ws, w0); put(hs, h0);
    GtkWidget *keep = mk(GTK_TYPE_CHECK_BUTTON, { { "label", "Scale proportionally" }, { "active", true } }), *size = combo();
    add(size, "", "Custom");
    for (int k : { 25, 50, 75, 150, 200 }) add(size, std::to_string(k), fmt("%d%%", k));
    for (auto &s : { Hit(640, 480), Hit(800, 600), Hit(1024, 768), Hit(1280, 1024), Hit(1920, 1080), Hit(3840, 2160) }) add(size, fmt("%dx%d", s.first, s.second), fmt("Fit in %d × %d", s.first, s.second));
    pick(size, "");
    auto busy = std::make_shared<bool>(false);
    auto follow = [=](GtkWidget *src) {
        if (*busy) return;
        *busy = true;
        if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(keep))) {
            if (src == ws) put(hs, MAX(1, nearest(value(ws) * h0 / w0)));
            else put(ws, MAX(1, nearest(value(hs) * w0 / h0)));
        }
        pick(size, "");
        *busy = false;
    };
    on(ws, "value-changed", follow); on(hs, "value-changed", follow);
    on(size, "changed", [=] {
        Str k = picked(size);
        if (k.empty()) return;
        *busy = true;
        double f;
        if (has(k, "x")) { auto p = partition(k, "x"); f = MIN(*to_real(p.a) / w0, *to_real(p.b) / h0); }
        else f = *to_real(k) / 100;
        put(ws, MAX(1, nearest(w0 * f))); put(hs, MAX(1, nearest(h0 * f)));
        *busy = false;
    });
    GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 8 }, { "row-spacing", 6 } });
    auto *grid = GTK_GRID(g);
    int r = 0;
    for (auto &[t, x] : { std::pair("Size:", size), std::pair("Width:", ws), std::pair("Height:", hs) }) { gtk_grid_attach(grid, label(t, "", { .x = 1 }), 0, r, 1, 1); gtk_grid_attach(grid, x, 1, r++, 1, 1); }
    gtk_grid_attach(grid, label("pixels", "aqua-small"), 2, 1, 1, 1); gtk_grid_attach(grid, label("pixels", "aqua-small"), 2, 2, 1, 1); gtk_grid_attach(grid, keep, 1, 3, 2, 1);
    alert(this, "Adjust the size of the picture:", fmt("Now %d × %d pixels.", w0, h0), { .buttons = { "Cancel", "OK" }, .icon = "cheetah-preview", .extra = g }, [=, me = Keep<Viewer>(this)](Str b) {
        if (b != "OK" || me->gone) return;
        int W = (int)value(ws), H = (int)value(hs);
        if (W != w0 || H != h0) me->altered(own(gdk_pixbuf_scale_simple(me->doc->pb, W, H, GDK_INTERP_HYPER)));
    });
}

void Viewer::act_adjust_color()
{
    if (pdf()) return;
    struct Shared { Ref<GdkPixbuf> orig; double v[3] = { 0, 0, 1 }; guint timer = 0; };         // exposure, contrast, saturation
    auto s = std::make_shared<Shared>();
    s->orig = doc->pb;
    int W = gdk_pixbuf_get_width(s->orig), H = gdk_pixbuf_get_height(s->orig);
    bool small = (int64_t)W * H <= 1600 * 1200;
    auto preview = [=, me = Keep<Viewer>(this)] {
        s->timer = 0;
        if (me->gone) return;
        auto src = small ? s->orig : own(gdk_pixbuf_scale_simple(s->orig, MAX(1, W / 3), MAX(1, H / 3), GDK_INTERP_BILINEAR));
        auto prev = adjusted(src, s->v[0], s->v[1], s->v[2]);
        if (!small) prev = own(gdk_pixbuf_scale_simple(prev, W, H, GDK_INTERP_BILINEAR));
        me->doc->pb = prev; me->redraw();
    };
    GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 10 }, { "row-spacing", 4 } });
    auto *grid = GTK_GRID(g);
    static const struct { const char *title; double lo, hi, plain; const char *less, *more; } ROWS[] = { { "Exposure:", -1, 1, 0, "Darker", "Lighter" }, { "Contrast:", -1, 1, 0, "Less", "More" }, { "Saturation:", 0, 2, 1, "Grey", "Vivid" } };
    std::array<GtkWidget *, 3> scales;
    for (int r = 0; r < 3; r++) {
        auto &x = ROWS[r];
        GtkWidget *c = scales[r] = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, x.lo, x.hi, .01); gtk_scale_set_draw_value(GTK_SCALE(c), false); gtk_widget_set_size_request(c, 220, -1); put(c, x.plain);
        gtk_scale_add_mark(GTK_SCALE(c), (x.lo + x.hi) / 2, GTK_POS_BOTTOM, nullptr);
        on(c, "value-changed", [=] { s->v[r] = value(c); if (!s->timer) s->timer = after(80, preview); });
        gtk_grid_attach(grid, label(x.title, "", { .x = 1 }), 0, r, 1, 1); gtk_grid_attach(grid, label(x.less, "aqua-small"), 1, r, 1, 1); gtk_grid_attach(grid, c, 2, r, 1, 1); gtk_grid_attach(grid, label(x.more, "aqua-small"), 3, r, 1, 1);
    }
    gtk_grid_attach(grid, button("Reset", [scales] { for (int r = 0; r < 3; r++) put(scales[r], ROWS[r].plain); }), 2, 3, 1, 1);
    alert(this, "Adjust Color", "Changes show in the window as you move the sliders.", { .buttons = { "Cancel", "OK" }, .icon = "cheetah-preview", .extra = g }, [s, me = Keep<Viewer>(this)](Str b) {
        stop(s->timer);
        if (me->gone) return;
        me->doc->pb = s->orig;
        if (b == "OK" && (s->v[0] != 0 || s->v[1] != 0 || s->v[2] != 1)) me->altered(adjusted(s->orig, s->v[0], s->v[1], s->v[2]));
        else me->redraw();
    });
}

/* ---- saving and exporting ---- */
void Viewer::write(const Str &p, Then then, const Str &kind, double quality, GdkPixbuf *pb)
{
    try { pictures::save(pb ? pb : doc->pb.p, p, kind.empty() ? pictures::kind_for(p) : kind, quality); }
    catch (const Trouble &e) {
        if (!e.domain) alert(this, e.what(), "Choose Export… and pick one of the formats offered."); else alert(this, "The picture could not be saved.", e.what());
        return;
    }
    if (pb) { say(fmt("Exported as “%s”.", base_name(p))); return; }
    set_modified(false);
    for (auto *l : { &past, &future }) for (auto &x : *l) x.second = true;             // what is on the disk is this one now
    std::erase_if(near, [&](auto &n) { return n.path == p; });
    if (then) then();
    else if (p != path) { kin.clear(); load(p); }
}

void Viewer::act_save(Then then)
{
    if (pdf() || !doc->edits) return;
    if (pictures::can_write(pictures::kind_for(path))) write(path, then);
    else act_export(then, true);
}

/* Save a copy in another format: PNG, JPEG, WebP, TIFF and more. */
void Viewer::act_export(Then then, bool keep)
{
    auto fmts = pictures::writable();
    GtkWidget *kinds = combo();
    for (auto &f : fmts) add(kinds, f.kind, f.label);
    Str cur = pictures::kind_for(path);
    pick(kinds, pictures::can_write(cur) && !pdf() ? cur : "png");
    GtkWidget *q = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 10, 100, 1); put(q, 90); gtk_widget_set_size_request(q, 180, -1); gtk_scale_set_value_pos(GTK_SCALE(q), GTK_POS_RIGHT);
    GtkWidget *qrow = hbox({ label("Quality:", "", { .x = 1 }), q }, { .spacing = 8 });
    GtkWidget *g = vbox({ hbox({ label("Format:", "", { .x = 1 }), kinds }, { .spacing = 8 }), qrow }, { .spacing = 8 });
    GtkWidget *dpi = nullptr;
    if (pdf()) {
        dpi = combo();
        for (auto *k : { "72", "150", "300" }) add(dpi, k, Str(k) + " dpi");
        pick(dpi, "150"); pack(g, hbox({ label("Resolution:", "", { .x = 1 }), dpi }, { .spacing = 8 }));
    }
    auto f = [=] { gtk_widget_set_sensitive(qrow, pictures::lossy(picked(kinds))); };
    f(); on(kinds, "changed", f);
    auto chosen = [=, me = Keep<Viewer>(this)](Str b) {
        if (b != "Choose…" || me->gone) return;
        Str kind = picked(kinds), ext;
        for (auto &x : fmts) if (kind == x.kind) ext = x.ext;
        Str base = split_ext(base_name(me->path)).first + (me->pdf() ? fmt(" page %d", me->page) : "");
        double quality = value(q);
        int dots = dpi ? (int)to_int(picked(dpi)).value_or(150) : 0;       // now: the sheet is gone by the time there is a name
        file_dialog(me.p, { .save = true, .title = "Export", .folder = dir_name(me->path), .name = base + "." + ext }, [=](Str p) {
            if (me->gone) return;
            if (split_ext(p).second.empty()) p += "." + ext;
            if (me->pdf()) {
                Ref<GdkPixbuf> pb;
                try { pb = me->paper().picture(me->page, dots); }
                catch (const Trouble &e) { alert(me.p, "The page could not be exported.", e.what()); return; }
                me->write(p, nullptr, kind, quality, pb);
            } else if (keep) me->write(p, then, kind, quality);
            else me->write(p, nullptr, kind, quality, me->doc->pb);
        });
    };
    Str what = pdf() ? fmt("page %d", page) : fmt("“%s”", base_name(path));
    alert(this, (keep ? "Save " : "Export ") + what + " as:", "", { .buttons = { "Cancel", "Choose…" }, .icon = "cheetah-preview", .extra = g }, chosen);
}

bool Viewer::on_close()
{
    quit_pending = false;
    if (!modified) return false;
    quit_pending = true;
    alert(this, fmt("Do you want to save the changes to “%s”?", base_name(path)), "Saving replaces the original picture.", { .buttons = { "Don't Save", "Cancel", "Save" } }, [me = Keep<Viewer>(this)](Str b) {
        me->quit_pending = false;
        if (me->gone) return;
        if (b == "Don't Save") me->destroy();
        else if (b == "Save") me->act_save([me] { if (!me->gone) me->destroy(); });
    });
    return true;
}

void Viewer::act_copy()
{
    if (gtk_widget_has_focus(query)) { emit(query, "copy-clipboard"); return; }
    if (pdf()) {
        if (tsel) { copy_text(tsel_text()); say(fmt("Copied %d words.", tsel_count())); }
        else say("Drag over some text first, or choose Select All.");
    } else if (doc->pb) gtk_clipboard_set_image(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), doc->pb);
}

void Viewer::act_select_all()
{
    if (gtk_widget_has_focus(query)) { gtk_editable_select_region(GTK_EDITABLE(query), 0, -1); return; }
    if (!pdf()) return;
    paper().read_text([me = Keep<Viewer>(this)] {
        if (me->gone || !me->pdf() || !me->paper().words) return;
        auto &ws = *me->paper().words;
        int first = 0, last = 0;
        for (int p = 1; p <= me->doc->pages; p++) if (!ws[p - 1].empty()) { if (!first) first = p; last = p; }
        if (first) me->tsel = { { first, 0 }, { last, (int)ws[last - 1].size() - 1 } };
        me->redraw(); me->update();
    });
}

void Viewer::act_wallpaper()
{
    if (pdf()) return;
    conf.set("desktop", "wallpaper", path);
    say(fmt("“%s” is now your desktop picture.", base_name(path)));
}

/* What the Finder answers on the bus; false if there is no bus. */
bool Viewer::finder(const char *method)
{
    auto bus = own(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr));
    if (!bus) return false;
    Str uri = uri_of(path);
    const char *uris[] = { uri.c_str(), nullptr };
    g_dbus_connection_call(bus, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", method, g_variant_new("(^ass)", uris, ""), nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
    return true;
}

void Viewer::act_trash()
{
    if (modified) return;
    Str old = path;
    if (kin.size() > 1) turn(1);
    Err e;
    if (!g_file_trash(own(g_file_new_for_path(old.c_str())), nullptr, &e)) { alert(this, "The picture could not be moved to the Trash.", e.text()); return; }
    if (auto i = std::find(kin.begin(), kin.end(), old); i != kin.end()) kin.erase(i);
    if (path == old) destroy();
    else { fill_thumbs(); update(); }
}

void Viewer::act_print()
{
    Keep<Viewer> me(this);
    bool p = pdf();
    auto op = own((GtkPrintOperation *)make_(GTK_TYPE_PRINT_OPERATION, { { "job-name", gtk_window_get_title(w) }, { "embed-page-setup", true }, { "n-pages", doc->pages } }));
    on(op, "draw-page", [this, p](GtkPrintOperation *, GtkPrintContext *ctx, int n) {
        cairo_t *cr = gtk_print_context_get_cairo_context(ctx);
        double W = gtk_print_context_get_width(ctx), H = gtk_print_context_get_height(ctx);
        auto pb = p ? paper().picture(n + 1, 300) : doc->pb;
        double w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), k = MIN(W / w, H / h);
        if (!p) k = MIN(k, gtk_print_context_get_dpi_x(ctx) / 96);
        cairo_translate(cr, (W - w * k) / 2, 0); cairo_scale(cr, k, k); gdk_cairo_set_source_pixbuf(cr, pb, 0, 0); cairo_paint(cr);
    });
    Err e;
    gtk_print_operation_run(op, GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG, w, &e);
    if (e) alert(this, "The document could not be printed.", e.text());
}

PROGRAM(Preview)
