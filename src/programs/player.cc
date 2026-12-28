/* Player: music and movies.
 *
 * cheetah-player [--enqueue] [FILE|FOLDER|URL …]
 *
 * A movie fills the window, with a controller under it (over it in full screen).
 * Music gets the display strip and the list. media.cc does the playing. */
#include "disc.h"
#include "movie.h"
#include "mpris.h"
#include "webvideo.h"

#include <cmath>
#include <pango/pangocairo.h>
using namespace media;

enum { ICON, TITLE, ARTIST, ALBUM, TIME, URI, NS };
static const char *PLAYING = "audio-volume-high-symbolic", *PAUSED = "audio-volume-muted-symbolic";
static const char *NONE = "app.none";                                   // an action nobody has: a line in a menu that only says something
static const char *COVERS[] = { "cover.jpg", "folder.jpg", "front.jpg", "cover.png", "folder.png", "front.png" };


struct PlayerWindow;
struct Player;

/* The display strip of the music player: cover, title, artist, time. */
struct Lcd : Slider {
    PlayerWindow *win;
    Surface art;
    Ref<PangoLayout> lay;
    explicit Lcd(PlayerWindow *win);
    std::pair<int, int> span() override { return { 58 + (art ? 48 : 0), gtk_widget_get_allocated_width(w) - 58 }; }
    void set_art(GdkPixbuf *pb);
    void draw(cairo_t *cr) override;
};

/* A small square button with a drawn sign: shuffle, repeat, list, bars, talk or full screen. */
struct Glyph {
    GtkWidget *w, *area;
    Str sign;
    bool one = false;
    gulong hid;
    Glyph(const char *sign, const char *tip, std::function<void()> fn);
    void show_on(bool on, bool one_ = false);                           // Change how it looks without acting.
    void paint(cairo_t *cr);
};

struct Gel { GtkWidget *b, *im; int size; };

struct PlayerWindow : Window, Holder {
    struct Face : Playing {                                             // what the bus sees
        PlayerWindow *p;
        explicit Face(PlayerWindow *p) : p(p) {}
        Str uri() override { return p->uri(); }
        Str title() override { return p->title_text(); }
        Str tag(const char *k) { auto i = p->engine->tags.find(k); return i == p->engine->tags.end() ? "" : i->second; }
        Str artist() override { return tag("artist"); }
        Str album() override { return tag("album"); }
        Str cover() override { return p->cover_uri; }
        Str wants() override { return p->engine->want; }
        int64_t length() override { return p->engine->length; }
        int64_t position() override { return p->engine->position(); }
        double loudness() override { return gtk_adjustment_get_value(p->vol); }
        double speed() override { return p->engine->speed; }
        bool any() override { return p->count_rows(); }
        void loudness(double v) override { gtk_adjustment_set_value(p->vol, v); }
        void raise() override { p->present(); }
        void play_pause() override { p->act_play(); }
        void halt() override { p->act_stop(); }
        void next() override { p->act_next(); }
        void previous() override { p->act_previous(); }
        void jump(double ns) override { p->seek(ns); }
    } face{ this };

    Player *player;
    Keep<Engine> gst;                                                   // files and the web
    Keep<disc::DiscEngine> discs;                                       // DVD and Blu-ray
    bool to_place = false;
    gint64 saved_at = 0;
    Order order;
    Teller teller;
    bool film = false, full = false, film_list = false;
    int failed = 0, scanning = 0, grown = 0, last_read = 0;
    guint quiet = 0, inhibit = 0, resting = 0, timer = 0, scan_id = 0, counting = 0;
    Str cover_uri;
    std::optional<Size> music_size;
    GtkWidget *info = nullptr;
    double shown_at = 0;
    Keep<webvideo::Lookup> asking;                                      // a page being looked up, and what its film is called
    std::map<Str, Str> web;
    std::unique_ptr<Screen> screen;
    std::unique_ptr<Lcd> lcd;
    std::unique_ptr<Timeline> line;
    Ref<GtkAdjustment> vol;
    Vec<Gel> plays;
    Vec<GtkWidget *> steps;
    std::unique_ptr<Glyph> b_shuffle, b_repeat, b_bars, b_list, b_full, b_talk;
    Ref<GtkWidget> music, movie;
    Ref<GtkListStore> store;
    GtkWidget *tree, *note, *count, *list, *hud, *plate;

    explicit PlayerWindow(Player *app);
    void actions();
    Str uri() const { return engine->uri; }

    /* the rows */
    GtkTreeModel *model() { return GTK_TREE_MODEL(store.p); }
    int count_rows() { return gtk_tree_model_iter_n_children(model(), nullptr); }
    bool row(int n, GtkTreeIter *i) { return gtk_tree_model_iter_nth_child(model(), i, nullptr, n); }
    Str text(GtkTreeIter *i, int c) { char *s = nullptr; gtk_tree_model_get(model(), i, c, &s, -1); return take(s); }
    double ns(GtkTreeIter *i) { double v; gtk_tree_model_get(model(), i, NS, &v, -1); return v; }
    void put(GtkTreeIter *i, int c, const Str &v) { gtk_list_store_set(store, i, c, valid(v).c_str(), -1); }
    void put_time(GtkTreeIter *i, double v) { gtk_list_store_set(store, i, TIME, clock(v).c_str(), NS, v, -1); }
    int now();                                                          // the row that plays, or -1
    bool now(GtkTreeIter *i) { int n = now(); return n >= 0 && row(n, i); }
    Vec<int> selected();

    Gel gel(const char *icon, int size, const char *tip);
    Vec<GtkWidget *> transport(int big, int small);
    GtkWidget *volume();
    void hold_scan(int by);
    void end_scan(bool done = false);
    void arrange();
    bool keep_shape() override;
    bool closed() override { return gone; }
    bool finding() override { return film && asking; }
    void set_film(bool on);
    void fit(double k);

    void told(const Str &what, const News &n);
    void on_measured();
    void on_moved();
    void on_tags();
    void on_cover(const Str &data);
    void on_levels(const Vec<double> &v);
    void on_error(const Str &text, bool missing);

    void append(const Strs &paths, bool play = false);
    void learned(const Str &uri, int64_t ns, const std::map<Str, Str> &tags);
    void count_up();
    void sort_by(int c);
    void play_row(int n);
    void ask_page(const Str &uri);
    void stop_asking() { if (asking) { asking->stop(); asking = nullptr; } }
    void answered(const Str &uri, const webvideo::Found &found, const Str &why);
    void fresh_track();
    void set_cover(GdkPixbuf *pb) { screen->cover = pb ? own((GdkPixbuf *)g_object_ref(pb)) : nullptr; lcd->set_art(pb); gtk_widget_queue_draw(screen->w); }
    void plan();
    void step(int by);
    void retitle();
    Str title_text();
    Str sub_text();
    void seek(double ns) { sought((double)engine->seek(ns)); }
    void sought(double ns) override;

    void act_play();
    void act_stop();
    bool on_disc() const { return engine.p == discs.p; }
    void use(Engine *e);
    void act_next();
    void act_previous();
    void choose_title(int n);
    void bookmark_this();
    void act_unbookmark();
    void open_bookmark(const Str &uri, const Str &title);
    void keep_place();
    void act_skip(int s) { seek((double)engine->position() + (double)s * SECOND); }
    void act_frame(int by) { engine->frame(by); update(); }
    void louder(double by) { gtk_adjustment_set_value(vol, gtk_adjustment_get_value(vol) + by); }
    void next_repeat();
    void show_repeat();
    void act_visualizer(bool on);
    void act_playlist(bool on);
    void act_copy() override;
    void act_subtitles();
    void toggle_subtitles();
    void talk_menu();
    void act_info();
    Vec<std::pair<Str, Str>> facts();
    void volumed();
    void keep_volume();
    void act_full_screen() { if (full) gtk_window_unfullscreen(w); else gtk_window_fullscreen(w); }
    void stated(GdkEventWindowState *e);
    void point(bool on);
    void wake();
    bool rest();
    void clicked(GdkEventButton *e);
    void wheel(GdkEventScroll *e);
    bool key(GdkEventKey *e);
    void act_remove();
    void act_clear();
    void act_save_list();
    bool listmenu(GdkEventButton *e);
    void update();
    void destroyed() override;
    void activate(const char *name, GVariant *v = nullptr) { g_action_group_activate_action(G_ACTION_GROUP(w), name, v); }
    bool state(const char *name) { GVariant *v = g_action_group_get_action_state(G_ACTION_GROUP(w), name); bool on = g_variant_get_boolean(v); g_variant_unref(v); return on; }
};

struct Player : DocApp {
    Ref<GMenu> titles = own(g_menu_new()), marks = own(g_menu_new());
    GtkWidget *prefs = nullptr;
    Ref<GMenu> languages = own(g_menu_new()), subtitles = own(g_menu_new());
    std::optional<std::tuple<bool, Strs, Strs, Strs>> shown;
    std::unique_ptr<Mpris> mpris;

    explicit Player(const char *id = "org.cheetah.Player");
    Items menus() override;
    void actions() override;
    void startup() override;
    void shutdown() override;
    void fill_streams();
    void fill_bookmarks();
    void go_bookmark(int i);
    void act_preferences() override;
    void act_disc();
    Ref<GMenu> both_menu();
    void act_subtitle(const Str &v) { conf.set("player", "subtitles", v != "-1"); pick("text", v); }
    void pick(const char *kind, const Str &v);
    PlayerWindow *player();
    PlayerWindow *some_window() { auto *w = player(); return w ? w : new PlayerWindow(this); }
    void new_window() override { some_window()->present(); }
    void open_files(const Strs &paths, const Strs &options = {}) override;
    void ask_address(const char *title, const char *detail, std::function<void(Str)> go);
};

Lcd::Lcd(PlayerWindow *p) : Slider(p, 220, 54), win(p) {}

void Lcd::set_art(GdkPixbuf *pb)
{
    art = Surface();
    if (pb) {
        int W = gdk_pixbuf_get_width(pb), H = gdk_pixbuf_get_height(pb), s = gtk_widget_get_scale_factor(w);
        double k = 42. / std::max(W, H);
        auto small = own(gdk_pixbuf_scale_simple(pb, std::max(1, even(W * k * s)), std::max(1, even(H * k * s)), GDK_INTERP_BILINEAR));
        art = Surface(gdk_cairo_surface_create_from_pixbuf(small, s, nullptr));
    }
    gtk_widget_queue_draw(w);
}

void Lcd::draw(cairo_t *cr)
{
    int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), left = art ? 54 : 10;
    rounded(cr, .5, .5, W - 1, H - 1, 6);
    Gradient(0, 0, 0, H).stop(0, .76, .79, .68).stop(.10, .91, .93, .84).stop(.5, .90, .92, .82).stop(.51, .86, .89, .77).stop(1, .95, .96, .90).use(cr);
    cairo_fill_preserve(cr); cairo_set_source_rgb(cr, .45, .47, .42); cairo_set_line_width(cr, 1); cairo_stroke(cr);
    if (art) { cairo_set_source_surface(cr, art, 6, 6); cairo_paint(cr); }
    if (!lay) lay = own(gtk_widget_create_pango_layout(w, ""));
    pango_layout_set_width(lay, (W - left - 10) * PANGO_SCALE); pango_layout_set_alignment(lay, PANGO_ALIGN_CENTER); pango_layout_set_ellipsize(lay, PANGO_ELLIPSIZE_END);
    cairo_set_source_rgb(cr, .12, .14, .10);
    struct { Str t; int y, size; bool bold; } rows[] = { { win->title_text(), 4, 12, true }, { win->sub_text(), 20, 10, false } };
    for (auto &r : rows) {
        PangoFontDescription *f = pango_font_description_copy(pango_context_get_font_description(gtk_widget_get_pango_context(w)));
        pango_font_description_set_absolute_size(f, r.size * PANGO_SCALE); pango_font_description_set_weight(f, r.bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
        pango_layout_set_font_description(lay, f); pango_font_description_free(f);
        pango_layout_set_text(lay, r.t.c_str(), -1); cairo_move_to(cr, left, r.y); pango_cairo_show_layout(cr, lay);
    }
    double n = (double)win->engine->length;
    if (n <= 0) return;
    auto [a, b] = span();
    double y = H - 11, pos = place();
    words(cr, clock(pos * n), a - 8, y + 3.5, 9, true); words(cr, "-" + clock(n * (1 - pos)), b + 8, y + 3.5, 9);
    cairo_set_source_rgb(cr, .30, .32, .27); cairo_rectangle(cr, a + .5, y - 3.5, b - a - 1, 7); cairo_stroke(cr);
    cairo_set_source_rgba(cr, .30, .32, .27, .55); cairo_rectangle(cr, a + 1, y - 3, (b - a - 2) * pos, 6); cairo_fill(cr);
    double x = a + (b - a) * pos;
    cairo_move_to(cr, x, y - 6); cairo_line_to(cr, x + 6, y); cairo_line_to(cr, x, y + 6); cairo_line_to(cr, x - 6, y); cairo_close_path(cr); cairo_set_source_rgb(cr, .14, .16, .12); cairo_fill(cr);
}

/* ---- the small buttons ---- */
Glyph::Glyph(const char *s, const char *tip, std::function<void()> fn) : sign(s)
{
    w = mk(GTK_TYPE_TOGGLE_BUTTON, { { "can-focus", false }, { "tooltip-text", tip }, { "valign", GTK_ALIGN_CENTER } });
    style(w, "square");
    area = gtk_drawing_area_new(); gtk_widget_set_size_request(area, 16, 12); on(area, "draw", [this](GtkWidget *, cairo_t *cr) { paint(cr); }); gtk_container_add(GTK_CONTAINER(w), area);
    hid = on(w, "toggled", [fn = std::move(fn)] { fn(); });
}

void Glyph::show_on(bool on, bool one_)
{
    g_signal_handler_block(w, hid); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), on); g_signal_handler_unblock(w, hid); one = one_; gtk_widget_queue_draw(area);
}

void Glyph::paint(cairo_t *cr)
{
    foreground(cr, area); cairo_set_line_width(cr, 1.4);
    auto head = [&](double x, double y) { cairo_move_to(cr, x, y - 3); cairo_line_to(cr, x + 4, y); cairo_line_to(cr, x, y + 3); cairo_close_path(cr); cairo_fill(cr); };
    if (sign == "shuffle") {
        for (auto &[a, b] : { std::pair{ 3, 9 }, { 9, 3 } }) { cairo_move_to(cr, 0, a); cairo_line_to(cr, 3, a); cairo_curve_to(cr, 7, a, 6, b, 11, b); cairo_stroke(cr); head(11, b); }
    } else if (sign == "repeat") {
        cairo_move_to(cr, 10, 2.7); cairo_line_to(cr, 4, 2.7); cairo_arc_negative(cr, 4, 6, 3.3, -M_PI / 2, M_PI / 2); cairo_line_to(cr, 11, 9.3); cairo_arc_negative(cr, 11, 6, 3.3, M_PI / 2, -.3); cairo_stroke(cr); head(8, 2.7);
        if (one) { cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD); cairo_set_font_size(cr, 7); cairo_move_to(cr, 5.6, 8.6); cairo_show_text(cr, "1"); }
    } else if (sign == "list") {
        for (int y : { 2, 6, 10 }) { cairo_rectangle(cr, 1, y - 1, 2, 2); cairo_rectangle(cr, 5, y - .7, 10, 1.4); }
        cairo_fill(cr);
    } else if (sign == "bars") {
        for (auto &[x, h] : { std::pair{ 1., 5 }, { 4.6, 11 }, { 8.2, 8 }, { 11.8, 4 } }) cairo_rectangle(cr, x, 12 - h, 2.6, h);
        cairo_fill(cr);
    } else if (sign == "talk") {
        rounded(cr, 1.2, .7, 13.6, 8.4, 2.4); cairo_stroke(cr); cairo_move_to(cr, 4, 9); cairo_line_to(cr, 4, 12); cairo_line_to(cr, 7.6, 9); cairo_close_path(cr); cairo_fill(cr);
        struct { double x, y, n; } bits[] = { { 4, 3.4, 5 }, { 10, 3.4, 2 }, { 4, 6, 2 }, { 7, 6, 5 } };
        for (auto &b : bits) cairo_rectangle(cr, b.x, b.y - .6, b.n, 1.2);
        cairo_fill(cr);
    } else { cairo_rectangle(cr, 1.5, 1.5, 13, 9); cairo_stroke(cr); cairo_rectangle(cr, 4, 4, 5, 4); cairo_fill(cr); }
}

/* ---- bookmarks, the places videos were left at, and discs ---- */
static Str beside_settings(const char *name) { return path_join(dir_name(conf_path()), name); }

/* As Python writes them: through a file of its own, so that nothing is ever half there. */
static bool write_json(const Str &path, const Json &j, Str *why = nullptr)
{
    g_mkdir_with_parents(dir_name(path).c_str(), 0777);
    Str tmp = path + ".new", text = j.dump(1, true);
    FILE *f = fopen(tmp.c_str(), "wb");
    bool ok = f && fwrite(text.data(), 1, text.size(), f) == text.size();
    if (f) ok = !fclose(f) && ok;
    ok = ok && !rename(tmp.c_str(), path.c_str());
    if (!ok && why) *why = g_strerror(errno);
    return ok;
}

static Json read_json(const Str &path, Json::Kind kind)
{
    try { Json j = Json::parse(read_file(path)); if (j.kind == kind) return j; } catch (const Trouble &) {}
    return kind == Json::LIST ? Json::array() : Json::object();
}

/* In a menu a line has one underline shown only if it is given two. */
static Str underlined(const Str &s) { Str out; for (char c : s) { if (c == '_') out += c; out += c; } return out; }

struct Mark { Str uri, title; };
static Vec<Mark> read_bookmarks()
{
    Vec<Mark> out;
    for (auto &m : read_json(beside_settings("player-bookmarks.json"), Json::LIST).list)
        if (m.kind == Json::DICT && m["uri"].kind == Json::TEXT && m["title"].kind == Json::TEXT) out.push_back({ m["uri"].s, m["title"].s });
    return out;
}

static void write_bookmarks(Win *win, const Vec<Mark> &marks)
{
    Vec<Json> rows;
    for (auto &m : marks) rows.push_back(Json::object({ { "uri", m.uri }, { "title", m.title } }));
    Str why;
    if (!write_json(beside_settings("player-bookmarks.json"), Json::array(rows), &why)) alert(win, "The bookmark could not be saved.", why);
}

static Json read_places()
{
    Json all = read_json(beside_settings("player-places.json"), Json::DICT), out = Json::object();
    for (auto &[u, at] : all.dict) if (at.kind == Json::INT) out.dict.emplace_back(u, at);
    return out;
}

/* Remember where a video was left, or with 0 forget it. The 200 used last are kept. */
static void set_place(const Str &uri, int64_t at)
{
    if (uri.empty()) return;
    Json places = read_places();
    if (!places.remove(uri) && !at) return;
    if (at) places.dict.emplace_back(uri, Json(at));
    if (places.dict.size() > 200) places.dict.erase(places.dict.begin(), places.dict.end() - 200);
    write_json(beside_settings("player-places.json"), places);          // not worth stopping a film for
}

static Str disc_name(const Str &uri)
{
    auto p = disc::parts(uri);
    Str name;
    for (auto &[n, u] : disc::found()) { auto q = disc::parts(u); if (q.kind == p.kind && q.where == p.where) { name = n; break; } }
    if (name.empty()) {
        Str where = p.where;
        while (where.ends_with("/")) where.pop_back();
        name = p.kind == disc::BLURAY ? "Blu-ray Disc" : p.where.starts_with("/dev/") ? Str("DVD") : split_ext(base_name(where)).first;
    }
    return p.title < 0 ? name : fmt("%s, title %d", name, p.title + 1);
}

/* A disc's folder, its VIDEO_TS or BDMV folder, or an image of one, becomes the address of a disc. */
static Str as_disc(Str path)
{
    if (has(path, "://")) return path;
    Str bare = path;
    while (bare.ends_with("/")) bare.pop_back();
    Str last = lower(base_name(bare));
    if (last == "video_ts" || last == "bdmv") path = dir_name(bare);
    Str kind = g_file_test(path.c_str(), G_FILE_TEST_IS_DIR) ? disc::kind_of(path) : disc::is_image(path) ? disc::image_kind(path) : Str();
    return kind.empty() ? path : disc::address(kind, path);
}

/* ---- the window ---- */
PlayerWindow::PlayerWindow(Player *a) : Window(a, "Player", 560, 420), player(a),
    order(conf.flag("player", "shuffle"), conf.text("player", "repeat", "none")), teller([this](const Str &u, int64_t n, const std::map<Str, Str> &t) { learned(u, n, t); })
{
    gtk_widget_set_size_request(widget(), 340, 150);
    auto hear = [this](const Str &what, const News &n) { told(what, n); };
    gst = new Engine(hear); discs = new disc::DiscEngine(hear);
    engine = gst; engine->reading = conf.flag("player", "subtitles", true);
    screen = std::make_unique<Screen>(this); lcd = std::make_unique<Lcd>(this); line = std::make_unique<Timeline>(this);
    vol = Ref<GtkAdjustment>((GtkAdjustment *)make_(GTK_TYPE_ADJUSTMENT, { { "value", conf.real("player", "volume", .8) }, { "lower", 0 }, { "upper", 1 }, { "step-increment", .05 }, { "page-increment", .1 } }));
    gst->set_volume(gtk_adjustment_get_value(vol)); discs->set_volume(gtk_adjustment_get_value(vol));
    gulong id = on(vol, "value-changed", [this] { volumed(); });
    on(w, "destroy", [v = vol, id] { if (g_signal_handler_is_connected(v, id)) g_signal_handler_disconnect(v, id); });
    actions();

    b_shuffle = std::make_unique<Glyph>("shuffle", "Shuffle", [this] { activate("shuffle"); }); b_repeat = std::make_unique<Glyph>("repeat", "Repeat", [this] { next_repeat(); });
    b_bars = std::make_unique<Glyph>("bars", "Visualizer", [this] { activate("visualizer"); });
    b_list = std::make_unique<Glyph>("list", "Playlist", [this] { activate("playlist"); }); b_full = std::make_unique<Glyph>("full", "Full Screen", [this] { act_full_screen(); });
    b_talk = std::make_unique<Glyph>("talk", "Language and Subtitles", [this] { talk_menu(); });
    Kids kids;
    for (auto *x : transport(44, 32)) kids.push_back(x);
    kids.push_back(volume()); kids.push_back(X(lcd->w));
    music = Ref<GtkWidget>(hbox(kids, { .spacing = 6, .margin = 10 }));
    kids = { volume(), nullptr };
    for (auto *x : transport(40, 28)) kids.push_back(x);
    for (Kid x : Kids{ nullptr, b_talk->w, b_list->w, b_full->w }) kids.push_back(x);
    movie = Ref<GtkWidget>(vbox({ line->w, hbox(kids, { .spacing = 6 }) }, { .spacing = 2 }));
    css("window.film { background: #000; } .controller { padding: 8px; }");                         // stripes under every frame would be painted for nothing
    style(movie, "controller");

    store = own(gtk_list_store_new(7, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_DOUBLE));
    for (auto *s : { "row-inserted", "row-deleted", "rows-reordered" }) on(store, s, [this] { order.reset(); });
    tree = mk(GTK_TYPE_TREE_VIEW, { { "model", store.p }, { "reorderable", true }, { "search-column", TITLE } });
    auto *t = GTK_TREE_VIEW(tree);
    gtk_tree_selection_set_mode(gtk_tree_view_get_selection(t), GTK_SELECTION_MULTIPLE);
    GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes("", gtk_cell_renderer_pixbuf_new(), "icon-name", ICON, nullptr);
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(col, 22); gtk_tree_view_append_column(t, col);
    struct { const char *name; int c, w; } cols[] = { { "Song", TITLE, 200 }, { "Time", TIME, 54 }, { "Artist", ARTIST, 130 }, { "Album", ALBUM, 130 } };
    for (auto &x : cols) {
        auto *r = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "ellipsize", PANGO_ELLIPSIZE_END }, { "xalign", x.c == TIME ? 1 : 0 } });
        col = gtk_tree_view_column_new_with_attributes(x.name, r, "text", x.c, nullptr);
        gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(col, x.w); gtk_tree_view_column_set_resizable(col, true); gtk_tree_view_column_set_expand(col, x.c != TIME);
        gtk_tree_view_column_set_clickable(col, true); on(col, "clicked", [this, c = x.c] { sort_by(c); }); gtk_tree_view_append_column(t, col);
    }
    on(tree, "row-activated", [this](GtkTreeView *, GtkTreePath *p) { play_row(gtk_tree_path_get_indices(p)[0]); }); on(tree, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return listmenu(e); });
    note = label("Drop music or movies here,\nor choose Open… or Open Location… in the File menu.", "dim-label", { .x = .5, .justify = GTK_JUSTIFY_CENTER });
    gtk_widget_set_halign(note, GTK_ALIGN_CENTER); gtk_widget_set_valign(note, GTK_ALIGN_CENTER);
    GtkWidget *o = gtk_overlay_new(); gtk_container_add(GTK_CONTAINER(o), scrolled(tree)); gtk_overlay_add_overlay(GTK_OVERLAY(o), note); gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(o), note, true); gtk_widget_set_size_request(o, -1, 110);
    count = label("", "aqua-small", { .x = .5 });
    GtkWidget *foot = hbox({ b_shuffle->w, b_repeat->w, X(count), b_bars->w }, { .spacing = 4 }); gtk_container_set_border_width(GTK_CONTAINER(foot), 5); gtk_widget_set_margin_end(foot, 14);
    list = vbox({ X(o), foot }, { .spacing = 0 });
    pack(box, screen->w, true); gtk_box_pack_start(GTK_BOX(box), movie, false, true, 0); gtk_box_pack_start(GTK_BOX(box), music, false, true, 0); pack(box, list, true);
    hud = mk(GTK_TYPE_REVEALER, { { "transition-type", GTK_REVEALER_TRANSITION_TYPE_CROSSFADE }, { "halign", GTK_ALIGN_CENTER }, { "valign", GTK_ALIGN_END }, { "margin-bottom", 40 } });
    plate = gtk_event_box_new(); style(plate, "osd"); gtk_widget_set_size_request(plate, 560, -1); gtk_container_add(GTK_CONTAINER(hud), plate); gtk_overlay_add_overlay(GTK_OVERLAY(overlay), hud);
    gtk_widget_add_events(plate, GDK_POINTER_MOTION_MASK); on(plate, "motion-notify-event", [this] { wake(); });

    takes_files(box, [this](Strs p) { append(p, engine->want == "stopped" && !asking); });
    on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return key(e); }); on(w, "window-state-event", [this](GtkWidget *, GdkEventWindowState *e) { stated(e); });
    on(screen->w, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { clicked(e); return true; }); on(screen->w, "motion-notify-event", [this] { wake(); });
    on(screen->w, "scroll-event", [this](GtkWidget *, GdkEventScroll *e) { wheel(e); return true; });
    gtk_widget_show_all(overlay); gtk_widget_hide(hud); arrange(); update(); show_repeat(); b_shuffle->show_on(order.shuffle);
    gtk_widget_show(widget()); gtk_widget_grab_focus(tree);
}

void PlayerWindow::actions()
{
    act("play", [this] { act_play(); }); act("stop", [this] { act_stop(); }); act("next", [this] { act_next(); }); act("previous", [this] { act_previous(); });
    act("skip", [] {});                                                 // the original offers it too, and it does nothing there but complain
    act("ahead", [this] { act_skip(10); }); act("back", [this] { act_skip(-10); });
    act("frame-ahead", [this] { act_frame(1); }); act("frame-back", [this] { act_frame(-1); });
    act("louder", [this] { louder(.05); }); act("quieter", [this] { louder(-.05); });
    act_flag("mute", false, [this](bool on) { engine->set_mute(on); });
    act_flag("shuffle", conf.flag("player", "shuffle"), [this](bool on) { order.shuffle = on; order.reset(); b_shuffle->show_on(on); conf.set("player", "shuffle", on); plan(); });
    act_text("repeat", conf.text("player", "repeat", "none"), [this](Str v) { order.repeat = v; conf.set("player", "repeat", v); show_repeat(); plan(); });
    act_text("speed", "1.0", [this](Str v) { auto n = to_real(v); if (!n) return; engine->set_speed(*n); player->mpris->changed(); });
    act("half", [this] { fit(.5); }); act("normal", [this] { fit(1); }); act("double", [this] { fit(2); }); act("fill", [this] { fit(100); });
    act_flag("visualizer", false, [this](bool on) { act_visualizer(on); }); act_flag("playlist", true, [this](bool on) { act_playlist(on); });
    act("subtitles", [this] { act_subtitles(); }); act("info", [this] { act_info(); }); act("full-screen", [this] { act_full_screen(); });
    act("bookmark", [this] { bookmark_this(); }); act("unbookmark", [this] { act_unbookmark(); });
    act("remove", [this] { act_remove(); }); act("clear", [this] { act_clear(); }); act("save-list", [this] { act_save_list(); });
}

/* ---- the controls ---- */
Gel PlayerWindow::gel(const char *icon, int size, const char *tip)
{
    Gel g{ mk(GTK_TYPE_BUTTON, { { "relief", GTK_RELIEF_NONE }, { "can-focus", false }, { "tooltip-text", tip }, { "valign", GTK_ALIGN_CENTER } }), themed_icon(icon, size), size };
    style(g.b, "big-tool flat"); gtk_container_add(GTK_CONTAINER(g.b), g.im);
    return g;
}

/* Back, play and ahead. Holding back or ahead down winds through the track. */
Vec<GtkWidget *> PlayerWindow::transport(int big, int small)
{
    Gel back = gel("media-skip-backward", small, "Previous. Hold to go back."), play = gel("media-playback-start", big, "Play"), ahead = gel("media-skip-forward", small, "Next. Hold to go ahead.");
    on(play.b, "clicked", [this] { act_play(); }); plays.push_back(play); steps.push_back(back.b); steps.push_back(ahead.b);
    for (int by : { -1, 1 }) {
        GtkWidget *b = by < 0 ? back.b : ahead.b;
        on(b, "pressed", [this, by] { hold_scan(by); }); on(b, "released", [this] { end_scan(); });
        on(b, "clicked", [this, by] { if (scanning == -1) end_scan(true); else if (by < 0) act_previous(); else act_next(); });
    }
    return { back.b, play.b, ahead.b };
}

GtkWidget *PlayerWindow::volume()
{
    GtkWidget *s = mk(GTK_TYPE_SCALE, { { "orientation", GTK_ORIENTATION_HORIZONTAL }, { "adjustment", vol.p }, { "draw-value", false }, { "can-focus", false } });
    gtk_widget_set_size_request(s, 84, -1);
    GtkWidget *h = hbox({ themed_icon("audio-volume-low-symbolic", 16), s }, { .spacing = 2 }); gtk_widget_set_valign(h, GTK_ALIGN_CENTER);
    return h;
}

void PlayerWindow::hold_scan(int by)
{
    if (!engine->length) return;
    scanning = 1;
    scan_id = after(450, [this, by] { scan_id = after(220, [this, by] { act_skip(by * 5); return true; }); scanning = -1; });
}

/* The button came up. A click after winding does not also change the track. */
void PlayerWindow::end_scan(bool done)
{
    ::stop(scan_id);
    if (done || scanning == 1) scanning = 0;
}

/* ---- the shape of the window ---- */
/* Movies: picture, controller, and the list if asked for. Music: display strip and list, with the visualizer on top if asked for. */
void PlayerWindow::arrange()
{
    bool bars = state("visualizer");
    for (GtkWidget *x : { movie.p, music.p }) if (gtk_widget_get_parent(x) == plate) { gtk_container_remove(GTK_CONTAINER(plate), x); gtk_box_pack_start(GTK_BOX(box), x, false, true, 0); gtk_box_reorder_child(GTK_BOX(box), x, 1); }
    show(screen->w, film || bars); b_bars->show_on(bars);
    show(movie, film); show(music, !film);
    show(list, !full && (!film || film_list)); b_list->show_on(film_list); b_full->show_on(full);
    gtk_container_child_set(GTK_CONTAINER(box), list, "expand", !film, nullptr); gtk_widget_set_size_request(list, -1, film ? 170 : -1);         // the picture gets the room, not its list
    set_state("playlist", film_list || !film); enable("playlist", film);
    if (full) {
        GtkWidget *x = film ? movie : music;
        gtk_container_remove(GTK_CONTAINER(box), x); gtk_container_add(GTK_CONTAINER(plate), x); gtk_widget_show(screen->w); gtk_widget_show(hud); wake();
    } else gtk_widget_hide(hud);
    engine->watch_levels((bars || full) && !film);
    style(widget(), "film", film || full); style(movie, "background", !full);
}

/* After resizing, a movie's window takes the proportions of the picture again. (GTK's own aspect hint would count the controller too.) */
bool PlayerWindow::keep_shape()
{
    auto s = engine->shape;
    GdkWindow *g = gtk_widget_get_window(widget());
    if (!film || !s || !g || full || film_list || gdk_window_get_state(g) & (GDK_WINDOW_STATE_MAXIMIZED | GDK_WINDOW_STATE_TILED)) return false;
    GdkModifierType mask;
    gdk_window_get_device_position(g, gdk_seat_get_pointer(gdk_display_get_default_seat(gtk_widget_get_display(widget()))), nullptr, nullptr, &mask);
    if (mask & GDK_BUTTON1_MASK) return true;                           // still being dragged
    int W, H, rest;
    gtk_window_get_size(w, &W, &H); gtk_widget_get_preferred_height(movie, nullptr, &rest);
    int h = even((double)W * s->second / s->first) + rest;
    if (std::abs(h - H) > 2) gtk_window_resize(w, W, h);
    return false;
}

void PlayerWindow::set_film(bool on)
{
    if (on == film) return;
    if (on) { Size s; gtk_window_get_size(w, &s.first, &s.second); music_size = s; }
    film = on; arrange();
    if (!on && music_size && !full) gtk_window_resize(w, music_size->first, music_size->second);
}

/* Size the window to the movie. */
void PlayerWindow::fit(double k)
{
    auto s = engine->shape;
    GdkWindow *g = gtk_widget_get_window(widget());
    if (!s || !film || full || gtk_window_is_maximized(w) || !g) return;
    GdkRectangle a;
    gdk_monitor_get_workarea(gdk_display_get_monitor_at_window(gtk_widget_get_display(widget()), g), &a);
    double f = gtk_widget_get_scale_factor(widget());
    int rest;
    gtk_widget_get_preferred_height(movie, nullptr, &rest);
    if (film_list) rest += 170;
    double W = s->first / f, H = s->second / f;
    k = std::min({ k, (a.width - 40) / W, (a.height - rest - 50) / H }); k = std::max({ k, 340 / W, 120 / H });
    gtk_window_resize(w, even(W * k), even(H * k) + rest);
}

/* ---- what the engine tells ---- */
void PlayerWindow::told(const Str &what, const News &n)
{
    if (what == "frame") gtk_widget_queue_draw(screen->w);
    else if (what == "shape") { if (film) fit(1); }
    else if (what == "measured") on_measured();
    else if (what == "tracks") player->fill_streams();
    else if (what == "moved") on_moved();
    else if (what == "tags") on_tags();
    else if (what == "cover") on_cover(n.text);
    else if (what == "levels") on_levels(n.levels);
    else if (what == "state") update();
    else if (what == "ended") { set_place(engine->uri, 0); if (order.repeat == "one") seek(0); else step(1); }
    else if (what == "error") on_error(n.text, n.missing);
}

void PlayerWindow::on_measured()
{
    Engine &e = *engine;
    GtkTreeIter i;
    if (now(&i) && e.length) put_time(&i, (double)e.length);
    bool fresh = e.video && !film;
    if (e.video || e.length || e.want != "stopped") set_film(e.video);
    if (fresh) fit(1);
    if (to_place && e.video && e.length) {                              // go on where you left this video, if that is wanted
        to_place = false;
        if (conf.flag("player", "remember", false)) {
            Json places = read_places();
            int64_t at = places[e.uri].whole();
            if (at && at < e.length) seek((double)at);
        }
    }
    failed = 0; count_up(); update();
}

/* The next song began by itself. */
void PlayerWindow::on_moved()
{
    GtkTreeIter i;
    int from = now();
    if (from >= 0 && row(from, &i)) put(&i, ICON, "");
    std::optional<int> to = order.repeat != "one" ? order.step(from, count_rows()) : from;
    Vec<int> rows;
    for (int n = 0; row(n, &i); n++) if (text(&i, URI) == uri()) rows.push_back(n);
    if (!rows.empty() && row(to && std::find(rows.begin(), rows.end(), *to) != rows.end() ? *to : rows[0], &i)) put(&i, ICON, PLAYING);
    fresh_track();
}

static const std::pair<const char *, int> TAGS[] = { { "title", TITLE }, { "artist", ARTIST }, { "album", ALBUM } };

void PlayerWindow::on_tags()
{
    GtkTreeIter i;
    auto &t = engine->tags;
    for (auto &[k, v] : web) t[k] = v;
    if (now(&i)) for (auto &[k, c] : TAGS) if (auto x = t.find(k); x != t.end() && !x->second.empty() && text(&i, c) != x->second) put(&i, c, x->second);
    retitle();
}

void PlayerWindow::on_cover(const Str &data)
{
    auto l = own(gdk_pixbuf_loader_new());
    bool ok = gdk_pixbuf_loader_write(l, (const guchar *)data.data(), data.size(), nullptr);
    if (gdk_pixbuf_loader_close(l, nullptr) && ok) set_cover(gdk_pixbuf_loader_get_pixbuf(l));
}

void PlayerWindow::on_levels(const Vec<double> &v)
{
    if (v.empty() || film) return;
    int size = (int)v.size();
    for (int n = 0; n < BANDS; n++) {                                   // wider bands towards the treble, as ears hear
        int a = (int)(size * (std::pow(2, (double)n / BANDS * 6) - 1) / 63), b = std::max(a + 1, (int)(size * (std::pow(2, (double)(n + 1) / BANDS * 6) - 1) / 63));
        double most = -1e9;
        for (int i = a; i < b && i < size; i++) most = std::max(most, v[i]);
        screen->levels[n] = std::max(std::min(1., std::max(0., (most + 70) / 60)), screen->levels[n] - .07);
    }
    gtk_widget_queue_draw(screen->w);
}

void PlayerWindow::on_error(const Str &why, bool missing)
{
    Str name = title_text();
    failed++; update();
    if (failed < std::min(5, count_rows())) { step(1); return; }        // skip a bad track, but not for ever
    failed = 0;
    alert(this, "“" + name + "” cannot be played.", missing ? Str("The package gstreamer1.0-libav or gstreamer1.0-plugins-ugly may be needed for this kind of file.")
          : why + (on_web(uri()) ? "\n\nIf this is a page with a video on it, choose Open Video Page… in the File menu." : ""));
}

/* ---- the list ---- */
int PlayerWindow::now()
{
    GtkTreeIter i;
    for (int n = 0; row(n, &i); n++) if (!text(&i, ICON).empty()) return n;
    return -1;
}

Vec<int> PlayerWindow::selected()
{
    Vec<int> v;
    GList *l = gtk_tree_selection_get_selected_rows(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), nullptr);
    for (GList *i = l; i; i = i->next) v.push_back(gtk_tree_path_get_indices((GtkTreePath *)i->data)[0]);
    g_list_free_full(l, (GDestroyNotify)gtk_tree_path_free);
    return v;
}

static Str file_uri(const Str &p) { return take(g_filename_to_uri(p.c_str(), nullptr, nullptr)); }     // as it is written, .. and all

void PlayerWindow::append(const Strs &paths, bool play)
{
    int first = count_rows();
    Strs fresh;
    Strs given;
    for (auto &p : paths) given.push_back(as_disc(p));
    for (auto &p : expand(given)) {
        bool address = has(p, "://");
        Str u = address ? p : file_uri(p);
        if (webvideo::known(u)) if (Str x = webvideo::page(u); !x.empty()) u = x;
        Str n = disc::is_disc(u) ? disc_name(u) : address ? webvideo::name_of(u) : split_ext(base_name(p)).first;
        gtk_list_store_insert_with_values(store, nullptr, -1, ICON, "", TITLE, valid(n.empty() ? p : n).c_str(), ARTIST, "", ALBUM, "", TIME, "", URI, valid(u).c_str(), NS, 0., -1);
        if (u.starts_with("file:")) fresh.push_back(u);
    }
    if (play && count_rows() > first) play_row(first);
    else if (play && !paths.empty()) alert(this, "There is nothing to play here.", "None of the files are music or movies.");
    teller.ask(fresh); count_up(); update();
}

void PlayerWindow::learned(const Str &u, int64_t length, const std::map<Str, Str> &tags)
{
    GtkTreeIter i;
    for (int n = 0; row(n, &i); n++) {
        if (text(&i, URI) != u) continue;
        if (length && !ns(&i)) put_time(&i, (double)(uint64_t)length);          // of an unknown length: the largest number there is
        for (auto &[k, c] : TAGS) if (auto t = tags.find(k); t != tags.end() && !t->second.empty() && text(&i, c) != t->second) put(&i, c, t->second);
    }
    if (!counting) counting = after(200, [me = Keep<PlayerWindow>(this)] { if (!me->gone) me->count_up(); });
}

void PlayerWindow::count_up()
{
    counting = 0;
    GtkTreeIter i;
    int n = 0;
    double total = 0;
    for (; row(n, &i); n++) total += ns(&i);
    set_label(count, n ? plural(n, "item") + (total ? ", " + clock(total) + " total time" : "") : ""); show(note, !n);
}

/* A click on a heading puts the list itself in that order, so it also plays that way; a second click turns it round. */
void PlayerWindow::sort_by(int c)
{
    GtkTreeIter i;
    Vec<std::pair<Str, double>> rows;
    Vec<int> to;
    for (int n = 0; row(n, &i); n++) { rows.emplace_back(c == TIME ? "" : text(&i, c), ns(&i)); to.push_back(n); }
    std::stable_sort(to.begin(), to.end(), [&](int a, int b) { return c == TIME ? rows[a].second < rows[b].second : natural_compare(rows[a].first, rows[b].first) < 0; });
    if (std::is_sorted(to.begin(), to.end())) std::reverse(to.begin(), to.end());
    if (!to.empty()) gtk_list_store_reorder(store, to.data());
    plan();
}

void PlayerWindow::play_row(int n)
{
    keep_place(); to_place = true;
    stop_asking(); web.clear();
    GtkTreeIter i;
    if (now(&i)) put(&i, ICON, "");
    if (!row(n, &i)) return;
    put(&i, ICON, PLAYING);
    Str u = text(&i, URI), path = path_of_uri(u), sub = !path.empty() && ends_with(lower(path), VIDEO) ? subtitles_for(path) : "";
    screen->levels.assign(BANDS, 0);
    use(disc::is_disc(u) ? (Engine *)discs.p : gst.p);
    /* Go to the video view at once, not when the file has been opened; should there be no picture after all, on_measured goes back. */
    if (disc::is_disc(u) || webvideo::is_page(u) || ends_with(lower(path.empty() ? u : path), VIDEO)) set_film(true);
    if (webvideo::is_page(u)) { ask_page(u); return; }
    engine->load(u, sub);
    if (exists(path)) gtk_recent_manager_add_item(gtk_recent_manager_get_default(), file_uri(path).c_str());
    fresh_track();
}

/* Hand over between the two engines; only one holds anything at a time. */
void PlayerWindow::use(Engine *e)
{
    Engine *old = engine;
    if (e == old) return;
    old->stop(); old->leave(); engine = e;
    e->reading = old->reading; e->speed = old->speed;
    e->set_volume(gtk_adjustment_get_value(vol)); e->set_mute(state("mute"));
    int f = gtk_widget_get_scale_factor(widget());
    e->show_in(gtk_widget_get_allocated_width(screen->w) * f, gtk_widget_get_allocated_height(screen->w) * f);
}

/* A page with a film or a list of them: yt-dlp says where to get it, which takes a few seconds. */
void PlayerWindow::ask_page(const Str &u)
{
    engine->expect(u);
    asking = new webvideo::Lookup(u, [this, u](const webvideo::Found &f, const Str &why) { answered(u, f, why); });
    asking->begin(); fresh_track();
}

void PlayerWindow::answered(const Str &u, const webvideo::Found &found, const Str &why)
{
    asking = nullptr;
    GtkTreeIter i;
    int at = now();
    bool here = at >= 0 && row(at, &i) && text(&i, URI) == u;
    if (!why.empty()) { on_error(why, false); return; }
    if (!found.entries.empty()) {                                       // the films take the place of their list
        if (!here) { act_stop(); return; }
        int n = at;
        for (auto &e : found.entries) gtk_list_store_insert_with_values(store, nullptr, ++n, ICON, "", TITLE, valid(e.title).c_str(), ARTIST, "", ALBUM, "", TIME, e.seconds ? clock(e.seconds * SECOND).c_str() : "", URI, valid(e.page).c_str(), NS, e.seconds * SECOND, -1);
        row(at, &i); gtk_list_store_remove(store, &i); count_up(); play_row(at); return;
    }
    web.clear();
    if (!found.title.empty()) web["title"] = found.title;
    if (!found.artist.empty()) web["artist"] = found.artist;
    if (here) {
        for (auto &[k, c] : TAGS) if (auto x = web.find(k); x != web.end()) put(&i, c, x->second);
        if (found.seconds) put_time(&i, found.seconds * SECOND);
    }
    engine->load(u, "", found.parts);
    for (auto &[k, v] : web) engine->tags[k] = v;
    count_up(); fresh_track();
}

void PlayerWindow::fresh_track()
{
    set_cover(nullptr); cover_uri.clear();
    Str path = path_of_uri(uri());
    if (!path.empty() && !ends_with(lower(path), VIDEO)) {
        std::map<Str, Str> have;
        for (auto &n : list_dir(dir_name(path))) have[lower(n)] = n;
        for (auto *n : COVERS) if (auto x = have.find(n); x != have.end()) {
            Str c = path_join(dir_name(path), x->second);
            if (auto pb = own(gdk_pixbuf_new_from_file_at_size(c.c_str(), 600, 600, nullptr))) { set_cover(pb); cover_uri = file_uri(c); }
            break;
        }
    }
    retitle(); update(); gtk_widget_queue_draw(screen->w);
}

/* Tell the engine what follows, so that songs run on without a gap. */
void PlayerWindow::plan()
{
    auto k = engine->want != "stopped" ? order.peek(now(), count_rows()) : std::nullopt;
    GtkTreeIter i;
    Str u = k && row(*k, &i) ? text(&i, URI) : "";
    engine->coming(webvideo::is_page(u) || disc::is_disc(u) ? "" : u);
}

void PlayerWindow::step(int by) { if (auto k = order.step(now(), count_rows(), by)) play_row(*k); else act_stop(); }
void PlayerWindow::retitle() { title(title_text()); gtk_widget_queue_draw(lcd->w); player->mpris->changed(); }

Str PlayerWindow::title_text()
{
    if (uri().empty()) return "Player";
    GtkTreeIter i;
    if (auto t = engine->tags.find("title"); t != engine->tags.end() && !t->second.empty()) return t->second;
    return now(&i) ? text(&i, TITLE) : webvideo::name_of(uri());
}

Str PlayerWindow::sub_text()
{
    if (uri().empty()) return "Open or drop some music or a movie";
    if (asking) return "Finding the video…";
    Strs v{ face.artist(), face.album() };
    std::erase(v, "");
    return join(" — ", v);
}

void PlayerWindow::sought(double ns) { player->mpris->seeked((int64_t)ns); gtk_widget_queue_draw(lcd->w); gtk_widget_queue_draw(line->w); }

/* ---- commands ---- */
void PlayerWindow::act_play()
{
    Engine &e = *engine;
    if (e.want == "playing") { e.pause(); keep_place(); }
    else if (!e.uri.empty() && e.want == "paused") e.play();
    else if (asking) return;
    else if (count_rows()) { auto v = selected(); play_row(!v.empty() ? v[0] : std::max(0, now())); }
    else player->act_open();
    update();
}

void PlayerWindow::act_stop() { keep_place(); stop_asking(); engine->stop(); screen->levels.assign(BANDS, 0); update(); gtk_widget_queue_draw(screen->w); }
void PlayerWindow::act_next() { if (!(on_disc() && discs->go_chapter(1))) step(1); }

void PlayerWindow::act_previous()
{
    if (on_disc() && discs->go_chapter(-1)) return;                     // on a disc they go from chapter to chapter
    if (engine->position() > 3 * SECOND) seek(0); else step(-1);
}

/* Another of the titles on the disc takes the place of the one playing. */
void PlayerWindow::choose_title(int n)
{
    GtkTreeIter i;
    int at = now();
    if (at < 0 || !on_disc() || !row(at, &i)) return;
    auto p = disc::parts(engine->uri);
    put(&i, URI, disc::address(p.kind, p.where, n));
    play_row(at);
}

void PlayerWindow::bookmark_this()
{
    GtkTreeIter i;
    if (!now(&i)) return;
    Str u = text(&i, URI);
    Vec<Mark> marks = read_bookmarks();
    std::erase_if(marks, [&](const Mark &m) { return m.uri == u; });
    marks.push_back({ u, title_text() });
    write_bookmarks(this, marks); player->fill_bookmarks();
}

void PlayerWindow::act_unbookmark()
{
    GtkTreeIter i;
    if (!now(&i)) return;
    Str u = text(&i, URI);
    Vec<Mark> marks = read_bookmarks();
    std::erase_if(marks, [&](const Mark &m) { return m.uri == u; });
    write_bookmarks(this, marks); player->fill_bookmarks();
}

void PlayerWindow::open_bookmark(const Str &u, const Str &title)
{
    GtkTreeIter i;
    int at = -1;
    for (int n = 0; at < 0 && row(n, &i); n++) if (text(&i, URI) == u) at = n;
    if (at < 0) {
        at = count_rows();
        gtk_list_store_insert_with_values(store, nullptr, -1, ICON, "", TITLE, valid(title).c_str(), ARTIST, "", ALBUM, "", TIME, "", URI, valid(u).c_str(), NS, 0., -1);
        if (u.starts_with("file:")) teller.ask({ u });
        count_up();
    }
    play_row(at);
}

/* Note how far into this video you are, if Player is to remember that. */
void PlayerWindow::keep_place()
{
    Engine &e = *engine;
    saved_at = g_get_monotonic_time();
    if (!conf.flag("player", "remember", false) || e.want == "stopped" || !(e.video && e.length)) return;
    int64_t at = e.position();
    set_place(e.uri, 10 * SECOND < at && at < e.length - 30 * SECOND ? at : 0);     // nothing to come back to at either end
}

void PlayerWindow::next_repeat() { activate("repeat", g_variant_new_string(order.repeat == "none" ? "all" : order.repeat == "all" ? "one" : "none")); }

void PlayerWindow::show_repeat()
{
    auto &r = order.repeat;
    b_repeat->show_on(r != "none", r == "one"); gtk_widget_set_tooltip_text(b_repeat->w, r == "all" ? "Repeat All" : r == "one" ? "Repeat One" : "Repeat");
}

void PlayerWindow::act_visualizer(bool on)
{
    int W, H;
    gtk_window_get_size(w, &W, &H); arrange();
    if (film || full) return;
    if (on) grown = 170;
    gtk_window_resize(w, W, std::max(300, H + (on ? grown : -grown)));
    if (!on) grown = 0;
}

void PlayerWindow::act_playlist(bool on)
{
    if (!film) return;
    auto s = engine->shape;
    double k = s ? std::min((double)gtk_widget_get_allocated_width(screen->w) / s->first, (double)gtk_widget_get_allocated_height(screen->w) / s->second) * gtk_widget_get_scale_factor(widget()) : 1;
    film_list = on; arrange();
    if (on) shown_at = k;
    fit(on ? k : std::max(k, shown_at));
}

/* The picture on show, as QuickTime does; for music, the title. */
void PlayerWindow::act_copy()
{
    cairo_surface_t *p = engine->picture;
    if (film && p) { auto pb = own(gdk_pixbuf_get_from_surface(p, 0, 0, cairo_image_surface_get_width(p), cairo_image_surface_get_height(p))); gtk_clipboard_set_image(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), pb); }
    else if (!uri().empty()) { Strs v{ title_text(), sub_text() }; std::erase(v, ""); copy_text(join(" — ", v)); }
}

void PlayerWindow::act_subtitles()
{
    if (!film) return;
    FileLook o{ .title = "Open Subtitles" };
    Strs ends;
    for (auto &e : SUBTITLES) ends.push_back("*" + e);
    o.filters = { { "Subtitles", ends }, { "All Files", { "*" } } };
    file_dialog(this, o, [me = Keep<PlayerWindow>(this)](Str p) {
        if (me->gone) return;
        try { me->engine->open_subtitles(p); conf.set("player", "subtitles", true); }
        catch (const Trouble &) { alert(me.p, "“" + valid(base_name(p)) + "” has no subtitles that Player can read.", "It reads SubRip, SubStation Alpha, WebVTT and MicroDVD files."); }
    });
}

/* The S key: off, and back to the ones that were on. */
void PlayerWindow::toggle_subtitles()
{
    int n = engine->track("text");
    if (n >= 0) { last_read = n; player->act_subtitle("-1"); }
    else if (film && !engine->tracks("text").empty()) player->act_subtitle(std::to_string(last_read));
}

void PlayerWindow::talk_menu()
{
    b_talk->show_on(false);
    GtkWidget *m = gtk_menu_new_from_model(G_MENU_MODEL(player->both_menu().p));
    gtk_menu_attach_to_widget(GTK_MENU(m), b_talk->w, nullptr);
    gtk_menu_popup_at_widget(GTK_MENU(m), b_talk->w, GDK_GRAVITY_NORTH_EAST, GDK_GRAVITY_SOUTH_EAST, nullptr);
}

/* Movie Info: what is playing, kept up to date while it shows. */
void PlayerWindow::act_info()
{
    if (info) { gtk_window_present(GTK_WINDOW(info)); return; }
    GtkWidget *x = info = mk(GTK_TYPE_WINDOW, { { "title", "Info" }, { "transient-for", w }, { "type-hint", GDK_WINDOW_TYPE_HINT_UTILITY }, { "resizable", false }, { "destroy-with-parent", true } });
    GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 10 }, { "row-spacing", 5 }, { "border-width", 14 } });
    std::map<Str, std::pair<GtkWidget *, GtkWidget *>> cells;
    int n = 0;
    for (auto *k : { "Title", "Artist", "Album", "Source", "Format", "Size", "Frames", "Data Rate", "Time", "Length" }) {
        GtkWidget *a = label(Str(k) + ":", "aqua-small", { .x = 1, .y = 0 }), *b = label("", "aqua-small", { .max = 34, .width = 34, .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
        gtk_grid_attach(GTK_GRID(g), a, 0, n, 1, 1); gtk_grid_attach(GTK_GRID(g), b, 1, n++, 1, 1); cells[k] = { a, b };
    }
    Keep<PlayerWindow> me(this);
    auto fill = [me, cells] {
        for (auto &[k, v] : me->facts()) {
            auto &[a, b] = cells.at(k);
            if (label_text(b) != v) set_label(b, v);
            show(a, !v.empty()); show(b, !v.empty());
        }
        return true;
    };
    gtk_container_add(GTK_CONTAINER(x), g); gtk_widget_show_all(g); fill();
    guint t = after(500, fill);
    on(x, "destroy", [me, t] { guint id = t; ::stop(id); me->info = nullptr; });
    on(x, "key-press-event", [](GtkWidget *x, GdkEventKey *e) { if (e->keyval != GDK_KEY_Escape) return false; gtk_widget_destroy(x); return true; }); gtk_widget_show(x);
}

Vec<std::pair<Str, Str>> PlayerWindow::facts()
{
    Engine &e = *engine;
    auto tag = [&](const char *k) { auto i = e.tags.find(k); return i == e.tags.end() ? Str() : i->second; };
    Str path = e.uri.empty() ? "" : path_of_uri(e.uri), size;
    int W = gtk_widget_get_allocated_width(screen->w), H = gtk_widget_get_allocated_height(screen->w);
    if (e.video && e.shape) {
        size = fmt("%d × %d pixels", e.shape->first, e.shape->second);
        if (W > 1) size += fmt(" (shown at %d%%)", even(100 * gtk_widget_get_scale_factor(widget()) * std::min((double)W / e.shape->first, (double)H / e.shape->second)));
    }
    double rate = e.bitrate;
    if (!path.empty() && e.length) if (int64_t n = file_size(path); n >= 0) rate = (double)n * 8 * SECOND / e.length;
    Strs kinds;
    if (e.video) kinds.push_back(tag("video-codec"));
    kinds.push_back(tag("audio-codec"));
    std::erase(kinds, "");
    return { { "Title", e.uri.empty() ? "Nothing is playing" : title_text() }, { "Artist", tag("artist") }, { "Album", tag("album") }, { "Source", path.empty() ? webvideo::plain(e.uri) : valid(path) }, { "Format", join(", ", kinds) }, { "Size", size },
             { "Frames", e.video && e.fps ? fmt("%.4g per second", e.fps) : "" }, { "Data Rate", rate ? fmt("%d kbit per second", even(rate / 1000)) : "" }, { "Time", e.uri.empty() ? "" : clock((double)e.position()) }, { "Length", e.length ? clock((double)e.length) : "" } };
}

void PlayerWindow::volumed()
{
    engine->set_volume(gtk_adjustment_get_value(vol));
    if (!quiet) quiet = after(800, [this] { quiet = 0; keep_volume(); player->mpris->changed(); });
}
void PlayerWindow::keep_volume() { conf.set("player", "volume", to_real(fmt("%.2f", gtk_adjustment_get_value(vol))).value_or(0)); }

/* ---- full screen ---- */
void PlayerWindow::stated(GdkEventWindowState *e)
{
    bool now = e->new_window_state & GDK_WINDOW_STATE_FULLSCREEN;
    if (now == full) return;
    full = now; arrange();
    if (!full) point(true);
}

void PlayerWindow::point(bool on)
{
    GdkWindow *g = gtk_widget_get_window(screen->w);
    if (!g) return;
    Ref<GdkCursor> none = on ? Ref<GdkCursor>() : own(gdk_cursor_new_from_name(gtk_widget_get_display(widget()), "none"));
    gdk_window_set_cursor(g, none);
}

/* In full screen the controller and the pointer show while the mouse moves, and for a moment after. */
void PlayerWindow::wake()
{
    if (!full) return;
    gtk_revealer_set_reveal_child(GTK_REVEALER(hud), true); point(true);
    ::stop(resting);
    resting = after(2500, [this] { return rest(); });
}

bool PlayerWindow::rest()
{
    if (full && (engine->want != "playing" || line->drag || lcd->drag)) return true;
    resting = 0;
    if (full) { gtk_revealer_set_reveal_child(GTK_REVEALER(hud), false); point(false); }
    return false;
}

/* ---- pointer and keys ---- */
void PlayerWindow::clicked(GdkEventButton *e)
{
    if (e->button == 1 && e->type == GDK_2BUTTON_PRESS) act_full_screen();
    else if (e->button == 3 && e->type == GDK_BUTTON_PRESS) {
        Items m{ { engine->want == "playing" ? "Pause" : "Play", "win.play" }, { "Next", "win.next" }, { "Previous", "win.previous" }, nullptr, { full ? "Leave Full Screen" : "Full Screen", "win.full-screen" } };
        if (film && !full) m.push_back({ "Playlist", "win.playlist" });
        popup(widget(), m + Items{ nullptr, { "Add Bookmark", "win.bookmark" }, { "Language", G_MENU_MODEL(player->languages.p) }, { "Subtitles", G_MENU_MODEL(player->subtitles.p) }, nullptr, { "Show Info", "win.info" } }, e);
    }
}

void PlayerWindow::wheel(GdkEventScroll *e)
{
    GdkScrollDirection d;
    if (gdk_event_get_scroll_direction((GdkEvent *)e, &d) && (d == GDK_SCROLL_UP || d == GDK_SCROLL_DOWN)) louder(d == GDK_SCROLL_UP ? .05 : -.05);
}

bool PlayerWindow::key(GdkEventKey *e)
{
    if (e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_MOD4_MASK)) return false;
    bool far = e->state & GDK_SHIFT_MASK, still = film && engine->want == "paused";
    Str K = key_name(gdk_keyval_to_lower(e->keyval));
    std::function<void()> f;
    if (K == "space") f = [this] { act_play(); };
    else if (K == "f") f = [this] { act_full_screen(); };
    else if (K == "m") f = [this] { activate("mute"); };
    else if (K == "s") f = [this] { toggle_subtitles(); };
    else if (K == "Delete") f = [this] { act_remove(); };
    else if (K == "Right" || K == "Left") {
        int by = K == "Right" ? 1 : -1;
        if (still && !far) f = [this, by] { act_frame(by); }; else f = [this, by, far] { act_skip(by * (far ? 60 : 10)); };
    }
    if (film && !film_list && !f) {
        if (K == "Up") f = [this] { louder(.05); };
        else if (K == "Down") f = [this] { louder(-.05); };
        else if (K == "Return") f = [this] { act_play(); };
        else if (K == "Home") f = [this] { seek(0); };
    }
    if (K == "Escape" && full) f = [this] { act_full_screen(); };
    if (!f) return false;
    f(); wake();
    return true;
}

void PlayerWindow::act_remove()
{
    Vec<int> v = selected();
    GtkTreeIter i;
    for (size_t k = v.size(); k--;) if (row(v[k], &i)) gtk_list_store_remove(store, &i);
    count_up(); update();
}

void PlayerWindow::act_clear() { act_stop(); gtk_list_store_clear(store); engine->leave(); set_cover(nullptr); set_film(false); retitle(); count_up(); update(); }

void PlayerWindow::act_save_list()
{
    file_dialog(this, { .save = true, .name = "Playlist.m3u8" }, [me = Keep<PlayerWindow>(this)](Str p) {
        if (Str l = lower(p); !l.ends_with(".m3u") && !l.ends_with(".m3u8")) p += ".m3u8";
        Str base = dir_name(p), out = "#EXTM3U\n";
        GtkTreeIter i;
        for (int n = 0; me->row(n, &i); n++) {
            Str u = me->text(&i, URI), q = path_of_uri(u);
            Strs names{ me->text(&i, ARTIST), me->text(&i, TITLE) };
            std::erase(names, "");
            int64_t s = (int64_t)(me->ns(&i) / SECOND);
            out += fmt("#EXTINF:%d,%s\n%s\n", s ? s : -1, join(" - ", names), q.empty() ? u : q.starts_with(base + "/") ? rel_path(q, base) : q);
        }
        try { write_file(p, out); }
        catch (const Trouble &e) { alert(me->gone ? nullptr : me.p, "The playlist could not be saved.", g_strerror(e.code)); }
    });
}

bool PlayerWindow::listmenu(GdkEventButton *e)
{
    if (e->button != 3) return false;
    auto *t = GTK_TREE_VIEW(tree);
    GtkTreePath *p = nullptr;
    if (gtk_tree_view_get_path_at_pos(t, (int)e->x, (int)e->y, &p, nullptr, nullptr, nullptr)) {
        if (!gtk_tree_selection_path_is_selected(gtk_tree_view_get_selection(t), p)) gtk_tree_view_set_cursor(t, p, nullptr, false);
        gtk_tree_path_free(p);
    }
    popup(widget(), { { "Add to Bookmarks", "win.bookmark" }, nullptr, { "Remove from Playlist", "win.remove" }, { "Clear Playlist", "win.clear" }, nullptr, { "Save Playlist…", "win.save-list" } }, e);
    return true;
}

/* ---- keeping things in step ---- */
void PlayerWindow::update()
{
    Engine &e = *engine;
    bool on = e.want == "playing", some = count_rows() > 0;
    for (auto &b : plays) { gtk_image_set_from_icon_name(GTK_IMAGE(b.im), on ? "media-playback-pause" : "media-playback-start", GTK_ICON_SIZE_DIALOG); gtk_image_set_pixel_size(GTK_IMAGE(b.im), b.size); gtk_widget_set_tooltip_text(b.b, on ? "Pause" : "Play"); }
    for (auto *b : steps) gtk_widget_set_sensitive(b, some);
    for (auto *n : { "next", "previous", "stop", "save-list", "clear" }) enable(n, some);
    for (auto *n : { "ahead", "back" }) enable(n, e.want != "stopped");
    for (auto *n : { "half", "normal", "double", "fill", "subtitles", "frame-ahead", "frame-back" }) enable(n, film);
    for (auto *n : { "copy", "info", "bookmark", "unbookmark" }) enable(n, !e.uri.empty());
    GtkTreeIter i;
    if (now(&i)) if (Str icon = on ? PLAYING : PAUSED; text(&i, ICON) != icon) put(&i, ICON, icon);
    if (on && !timer) timer = after(200, [this] {
        (film ? (Slider *)line.get() : lcd.get())->tick();
        if (g_get_monotonic_time() - saved_at > 5000000) keep_place();  // in case the program is not closed properly
        return true;
    });
    else if (!on && timer) ::stop(timer);
    if (on && e.video && !inhibit) inhibit = gtk_application_inhibit(player->app, w, GTK_APPLICATION_INHIBIT_IDLE, "Playing a movie");
    else if (inhibit && !(on && e.video)) { gtk_application_uninhibit(player->app, inhibit); inhibit = 0; }
    player->fill_streams();
    plan(); gtk_widget_queue_draw(lcd->w); gtk_widget_queue_draw(line->w); player->mpris->changed();
}

void PlayerWindow::destroyed()
{
    end_scan(true); keep_place();
    if (quiet) keep_volume();
    for (auto *t : { &timer, &resting, &quiet, &screen->timer, &counting }) ::stop(*t);
    stop_asking(); teller.close(); gst->close(); discs->close();
    if (inhibit) gtk_application_uninhibit(player->app, inhibit);
    player->mpris->changed();
}

/* ---- the program ---- */
Player::Player(const char *id)
{
    ident = id; name = "Player"; icon = "cheetah-player"; blurb = "Plays music and movies."; help_topic = "apps";
    Strs all;
    for (auto *v : { &AUDIO, &VIDEO, &LISTS }) for (auto &e : *v) all.push_back("*" + e);
    all.push_back("*.iso"); has_preferences = true;
    filters = { { "Music and Movies", all } };
    create_doc();
}

void Player::startup()
{
    mpris = std::make_unique<Mpris>(Mpris::Ways{ [this]() -> Playing * { auto *w = player(); return w ? &w->face : nullptr; }, [this] { act_quit(); }, [this](Str p) { open_files({ p }); } });
    DocApp::startup();
    act_param("open-bookmark", [this](Str v) { if (auto n = to_int(v)) go_bookmark((int)*n); });
    act_param("disc-title", [this](Str v) { auto n = to_int(v); if (auto *w = player(); w && n) w->choose_title((int)*n); });
    fill_streams(); fill_bookmarks();
}

void Player::fill_bookmarks()
{
    Items rows{ { "Add Bookmark", "win.bookmark" }, { "Remove Bookmark", "win.unbookmark" }, nullptr };
    Vec<Mark> all = read_bookmarks();
    for (size_t i = 0; i < all.size(); i++) rows.push_back({ underlined(all[i].title), fmt("app.open-bookmark::%d", (int)i) });
    if (all.empty()) rows.push_back({ "No Bookmarks Yet", NONE });
    fill_menu(marks, rows);
}

void Player::go_bookmark(int i)
{
    Vec<Mark> all = read_bookmarks();
    if (i >= 0 && i < (int)all.size()) { new_window(); player()->open_bookmark(all[i].uri, all[i].title); }
}

void Player::act_preferences()
{
    if (prefs) { gtk_window_present(GTK_WINDOW(prefs)); return; }
    GtkWidget *x = prefs = mk(GTK_TYPE_WINDOW, { { "title", "Player Preferences" }, { "resizable", false }, { "type-hint", GDK_WINDOW_TYPE_HINT_DIALOG } });
    if (auto *w = player()) gtk_window_set_transient_for(GTK_WINDOW(x), w->w);
    GtkWidget *check = gtk_check_button_new_with_label("Remember your place in videos");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check), conf.flag("player", "remember", false));
    on(check, "toggled", [](GtkToggleButton *c) {
        bool wanted = gtk_toggle_button_get_active(c);
        conf.set("player", "remember", wanted);
        if (!wanted) remove(beside_settings("player-places.json").c_str());
    });
    GtkWidget *content = vbox({ check, label("A video you open again goes on from where you left it.\nTurning this off forgets the places kept so far.", "aqua-small") }, { .spacing = 6 });
    gtk_container_set_border_width(GTK_CONTAINER(content), 18);
    gtk_container_add(GTK_CONTAINER(x), content); gtk_application_add_window(this->app, GTK_WINDOW(x));
    on(x, "destroy", [this] { prefs = nullptr; });
    on(x, "key-press-event", [](GtkWidget *w, GdkEventKey *e) -> gboolean { if (e->keyval != GDK_KEY_Escape) return false; gtk_widget_destroy(w); return true; });
    gtk_widget_show_all(x);
}

/* Play the film on the disc in the computer. */
void Player::act_disc()
{
    Strs have;
    for (auto &[name, uri] : disc::found()) have.push_back(uri);
    if (!have.empty()) { open_files(have); return; }
    new_window();
    alert(player(), "There is no DVD or Blu-ray disc with a film in the computer.", "A copy of one on the disk can be opened with Open…: an .iso file, or drop its folder on the window.");
}

/* However the program ends, playing stops first: the sound and picture run in threads of their own. */
void Player::shutdown() { for (auto *w : windows()) gtk_widget_destroy(GTK_WIDGET(w)); }

Items Player::menus()
{
    return { { "File", Items{ { "Open…", "app.open", "<Primary>o" }, { "Open Location…", "app.location", "<Primary>u" }, { "Open Video Page…", "app.video-page", "<Primary><Shift>u" }, { "Play Disc", "app.disc", "<Primary><Shift>o" }, { "Open Recent", G_MENU_MODEL(recents.p) }, nullptr, { "Save Playlist…", "win.save-list", "<Primary>s" },
                              { "Show Info", "win.info", "<Primary>i" }, nullptr, { "Close", "win.close", "<Primary>w" } } },
             { "Edit", Items{ { "Copy", "win.copy", "<Primary>c" }, { "Select All", "win.select-all", "<Primary>a" }, nullptr, { "Remove from Playlist", "win.remove" }, { "Clear Playlist", "win.clear" } } },
             { "Controls", Items{ { "Play or Pause", "win.play", "<Primary>p" }, { "Stop", "win.stop", "<Primary>period" }, { "Next", "win.next", "<Primary>Right" }, { "Previous", "win.previous", "<Primary>Left" }, nullptr, { "Ahead 10 Seconds", "win.ahead" }, { "Back 10 Seconds", "win.back" },
                                  { "Next Frame", "win.frame-ahead" }, { "Previous Frame", "win.frame-back" }, { "Disc Title", G_MENU_MODEL(titles.p) },
                                  { "Speed", Items{ { "Half", "win.speed::0.5" }, { "Three Quarters", "win.speed::0.75" }, { "Normal", "win.speed::1.0" }, { "One and a Quarter", "win.speed::1.25" }, { "One and a Half", "win.speed::1.5" }, { "Double", "win.speed::2.0" } } }, nullptr,
                                  { "Shuffle", "win.shuffle" }, { "Repeat", Items{ { "Off", "win.repeat::none" }, { "All", "win.repeat::all" }, { "One", "win.repeat::one" } } }, nullptr, { "Louder", "win.louder", "<Primary>Up" }, { "Quieter", "win.quieter", "<Primary>Down" }, { "Mute", "win.mute", "<Primary><Alt>Down" } } },
             { "Language", G_MENU_MODEL(languages.p) }, { "Subtitles", G_MENU_MODEL(subtitles.p) }, { "Bookmarks", G_MENU_MODEL(marks.p) },
             { "View", Items{ { "Half Size", "win.half", "<Primary>0" }, { "Normal Size", "win.normal", "<Primary>1" }, { "Double Size", "win.double", "<Primary>2" }, { "Fill Screen", "win.fill", "<Primary>3" }, { "Full Screen", "win.full-screen", "<Primary>f" }, nullptr, { "Playlist", "win.playlist", "<Primary>l" },
                              { "Visualizer", "win.visualizer", "<Primary>t" } } }, WINDOW, HELP };
}

void Player::actions()
{
    DocApp::actions();
    act_text("language", "", [this](Str v) { pick("audio", v); }); act_text("subtitle", "-1", [this](Str v) { act_subtitle(v); });
    act("location", [this] {
        ask_address("Open Location", "The address of a music or video file on the web, such as https://example.com/video.mp4, or of a stream.", [this](Str t) { open_files({ has(t, "://") ? t : "https://" + t }); });
    });
    act("disc", [this] { act_disc(); });
    act("video-page", [this] {
        ask_address("Open Video Page", "The address of a page with a video or a list of them, on YouTube and many other sites. Player finds the video with yt-dlp.", [this](Str t) {
            if (Str p = webvideo::page(t); !p.empty()) open_files({ p }); else alert(player(), "“" + t + "” is not the address of a web page.");
        });
    });
}

/* The menus Language and Subtitles, for the movie that is playing. */
void Player::fill_streams()
{
    auto *w = player();
    Engine *e = w ? w->engine.p : nullptr;
    bool film = e && (e->video || w->film);
    Strs voices, texts;
    if (film) { voices = e->tracks("audio"); texts = e->tracks("text"); }
    Strs names = w && w->on_disc() ? w->discs->titles() : Strs{};
    if (shown != std::tuple{ film, voices, texts, names }) {
        shown = { film, voices, texts, names };
        Items c;
        for (size_t i = 0; i < names.size(); i++) c.push_back({ underlined(names[i]), fmt("app.disc-title::%d", (int)i) });
        if (c.empty()) c.push_back({ "No Disc is Playing", NONE });
        fill_menu(titles, c);
        Items a, b;
        for (size_t i = 0; i < voices.size(); i++) a.push_back({ voices[i], fmt("app.language::%d", i) });
        if (a.empty()) a.push_back({ "No Languages to Choose", NONE });
        if (texts.empty()) b.push_back({ film ? "No Subtitles in This Movie" : "No Subtitles", NONE });
        else { b.push_back({ "Off", "app.subtitle::-1" }); for (size_t i = 0; i < texts.size(); i++) b.push_back({ texts[i], fmt("app.subtitle::%d", i) }); }
        fill_menu(languages, a); fill_menu(subtitles, b + Items{ nullptr, { "Open Subtitles…", "win.subtitles" } });
    }
    set_state("language", View(std::to_string(film ? e->track("audio") : -1))); set_state("subtitle", View(std::to_string(film ? e->track("text") : -1)));
}

/* Languages and subtitles in one menu, for the button under the movie. */
Ref<GMenu> Player::both_menu()
{
    auto m = own(g_menu_new());
    g_menu_append_section(m, "Language", G_MENU_MODEL(languages.p)); g_menu_append_section(m, "Subtitles", G_MENU_MODEL(subtitles.p));
    return m;
}

void Player::pick(const char *kind, const Str &v)
{
    auto *w = player();
    auto n = to_int(v);
    if (w && n) { w->engine->pick_track(kind, (int)*n); fill_streams(); }
}

PlayerWindow *Player::player() { for (auto *w : windows()) if (auto *p = dynamic_cast<PlayerWindow *>(Win::of(w))) return p; return nullptr; }

void Player::open_files(const Strs &paths, const Strs &options)
{
    auto *w = some_window();
    w->present(); w->append(paths, !has(options, "--enqueue") || w->uri().empty());
}

/* Ask for an address. One that was copied just before is filled in already. */
void Player::ask_address(const char *title, const char *detail, std::function<void(Str)> go)
{
    GtkWidget *e = ask_text(player(), title, { .value = "https://", .ok = "Open", .detail = detail }, [go = std::move(go)](Str t) { t = strip(t); if (t != "" && t != "https://") go(t); });
    gtk_entry_set_width_chars(GTK_ENTRY(e), 46);
    gtk_clipboard_request_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), [](GtkClipboard *, const char *s, gpointer d) {
        auto e = own((GtkWidget *)d);
        Str t = strip(s ? s : "");
        if ((t.starts_with("http://") || t.starts_with("https://")) && words_of(t).size() == 1 && gtk_widget_get_realized(e) && entry_text(e) == "https://") { set_entry(e, t); gtk_editable_select_region(GTK_EDITABLE(e.p), 0, -1); }
    }, g_object_ref(e));
}

PROGRAM(Player)
