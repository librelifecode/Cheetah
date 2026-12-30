/* International, Notifications, Printers, Bluetooth, Universal Access and Sharing. */
#include "preferences.h"

#include <clocale>
#include <ctime>
#include <langinfo.h>
#include <monetary.h>

namespace prefs {
/* ---- International ---------------------------------------------------------------------- */
/* [(name, description)] for the UTF-8 locales this computer has */
static Rows locales()
{
    static const Re named("\\s*locale:\\s*(\\S+)"), titled("\\s*title\\s*\\|\\s*(.+)"), utf("\\.utf-?8", "i"), of("\\s*locale\\s+for\\s+", "i");
    std::map<Str, Str> out;
    Str name;
    for (auto &line : lines_of(asked({ "locale", "-a", "-v" }))) {
        if (Match m = named.match(line)) { name = m[1]; continue; }
        Match m = titled.match(line);
        if (m && !name.empty() && utf.search(name) && !name.starts_with("C.") && !name.starts_with("POSIX")) {
            Str n = utf.sub(name, ".UTF-8"), t = strip(of.sub(strip(m[1]), " — "));
            out.emplace(n, t.empty() ? n : upper(cut(t, 0, 1)) + cut(t, 1));
        }
    }
    Rows v(out.begin(), out.end());
    std::stable_sort(v.begin(), v.end(), [](auto &a, auto &b) { return fold(a.second) < fold(b.second); });
    return v;
}

/* A date, a time, a number and a sum of money as this locale writes them. */
static Strs sample_of(const Str &name)
{
    locale_t l = newlocale(LC_ALL_MASK, name.c_str(), (locale_t)0);
    if (!l) return {};
    locale_t was = uselocale(l);
    struct tm t = {};
    t.tm_year = 126; t.tm_mday = 1; t.tm_hour = 15; t.tm_min = 30; t.tm_wday = 4; t.tm_isdst = -1;
    char number[128], money[128];
    Strs out = { strftime_text("%A, %x", t), strftime_text("%X", t) };
    snprintf(number, sizeof number, "%'.2f", 1234567.89);
    out.push_back(valid(number));
    out.push_back(localeconv()->frac_digits != CHAR_MAX && strfmon(money, sizeof money, "%n", 1234.56) > 0 ? valid(money) : "—");
    uselocale(was);
    freelocale(l);
    return out;
}

struct International : Pane {
    GtkWidget *ex[4];

    void build() override
    {
        Rows found = locales(), language = { { "", "As set for the whole computer" } }, formats = { { "", "The same as the language" } };
        language.insert(language.end(), found.begin(), found.end()); formats.insert(formats.end(), found.begin(), found.end());
        for (auto &x : ex) x = small("");
        form();
        row("Language:", { pop("international", "language", language, [this] { sample(); }) }, "The language of menus and messages, in programs that have it.");
        row("Formats:", { pop("international", "formats", formats, [this] { sample(); }) }, "How dates, times, numbers and money are written.");
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 10 }, { "row-spacing", 4 }, { "halign", GTK_ALIGN_CENTER } });
        const char *what[] = { "Date:", "Time:", "Number:", "Money:" };
        for (int n = 0; n < 4; n++) { gtk_grid_attach(GTK_GRID(g), label(what[n], "aqua-small", { .x = 1 }), 0, n, 1, 1); gtk_grid_attach(GTK_GRID(g), ex[n], 1, n, 1, 1); }
        GtkWidget *f = gtk_frame_new(" Examples "); gtk_container_add(GTK_CONTAINER(f), g); margins(g, 12, 12, 6, 8);
        add(f);
        if (found.size() < 2) {
            Str how = which("emerge").empty() ? "with “sudo dpkg-reconfigure locales”" : "by editing /etc/locale.gen and running “sudo locale-gen”";
            add(note("Only a few languages are installed. An administrator can add more " + how + ".", 70));
        }
        add(hbox({ small("Takes effect the next time you log in."), nullptr, button("Keyboard Layouts…", [this] { after(0, [w = Keep<Prefs>(win)] { if (!w->gone) w->open_pane("keyboard"); }); }),
                   button("Log Out…", [] { spawn({ "cheetah-ctl", "logout" }); }) }));
        sample();
    }
    void sample()
    {
        Str f = conf.text("international", "formats");
        if (f.empty()) f = conf.text("international", "language");
        if (f.empty()) f = env("LC_TIME");
        if (f.empty()) f = env("LANG", "C.UTF-8");
        Strs lines = sample_of(f);
        for (size_t n = 0; n < 4; n++) set_label(ex[n], n < lines.size() ? lines[n] : "—");
    }
};

/* ---- Notifications ---------------------------------------------------------------------- */
static void tree_each(GtkListStore *s, const std::function<void(GtkTreeIter &)> &fn)
{
    auto *m = GTK_TREE_MODEL(s);
    GtkTreeIter i;
    for (bool more = gtk_tree_model_get_iter_first(m, &i); more; more = gtk_tree_model_iter_next(m, &i)) fn(i);
}

struct Notifications : Pane {
    Ref<GtkListStore> store;

    void build() override
    {
        form();
        GtkWidget *shown = check("notifications", "enabled", "Show notifications from programs"), *quiet = check("notifications", "quiet", "Do Not Disturb: only list them under the bell, except urgent ones");
        margins(quiet, 18, -1, -1, -1);
        while_ticked(shown, [quiet](bool on) { sensitive(quiet, on); });
        row(nullptr, { vbox({ shown, quiet }, { .spacing = 4 }) });
        row(nullptr, { check("menubar", "notifications", "Show the bell in the menu bar") }, "It lists the notifications you missed, until you log out.");
        row("Show them at the:", { pop("notifications", "position", { { "top-right", "Top right" }, { "top-left", "Top left" }, { "bottom-right", "Bottom right" }, { "bottom-left", "Bottom left" } }) });
        row("Keep them for:", { slide("notifications", "seconds", 2, 20, 1, { .left = "", .right = "", .fmt = [](double v) { return fmt("%d seconds", (int)v); }, .marks = {} }).box });
        row(nullptr, { check("notifications", "sound", "Play a sound when one arrives") });
        line();
        add(label("Programs that have sent notifications. Untick one to silence it."));
        store = own(gtk_list_store_new(2, G_TYPE_BOOLEAN, G_TYPE_STRING));
        GtkWidget *t = tree(store);
        toggle_column(t, "", 0, [this](GtkTreeIter i) {
            gtk_list_store_set(store, &i, 0, (gboolean)!cell_flag(GTK_TREE_MODEL(store.p), &i, 0), -1);
            Strs muted;
            tree_each(store, [&](GtkTreeIter &r) { if (!cell_flag(GTK_TREE_MODEL(store.p), &r, 0)) muted.push_back(cell_text(GTK_TREE_MODEL(store.p), &r, 1)); });
            conf.set("notifications", "muted", join(";", muted));
        });
        column(t, "", 1, { { "ellipsize", PANGO_ELLIPSIZE_END }, { "ypad", 2 } });
        add(framed(t, 440, 130), true);
        add(hbox({ nullptr, button("Send a Test Notification", [this] { test(); }) }));
        follow(t, [this] { fill(); });
    }
    static Strs senders()
    {
        std::set<Str> all;
        for (auto &l : lines_of(read_or(path_join(dir_name(conf_path()), "notifiers")))) if (!strip(l).empty()) all.insert(strip(l));
        Strs v(all.begin(), all.end());
        std::stable_sort(v.begin(), v.end(), [](auto &a, auto &b) { return fold(a) < fold(b); });
        return v;
    }
    void fill()
    {
        Strs muted = split(conf.text("notifications", "muted"), ";");
        gtk_list_store_clear(store);
        for (auto &n : senders()) gtk_list_store_insert_with_values(store, nullptr, -1, 0, (gboolean)!has(muted, n), 1, n.c_str(), -1);
    }
    void test()
    {
        Err e;
        auto bus = own(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &e));
        if (bus.p) {
            GVariantBuilder actions, hints;
            g_variant_builder_init(&actions, G_VARIANT_TYPE("as")); g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
            GVariant *r = g_dbus_connection_call_sync(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
                g_variant_new("(susssasa{sv}i)", "System Preferences", 0u, "cheetah-preferences", "This is how notifications look", "They appear here, for as long as you chose.", &actions, &hints, -1), nullptr, G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &e);
            if (r) g_variant_unref(r);
        }
        if (e) alert(win, "No notification could be shown.", e.text());
        after(400, [me = Keep<Notifications>(this)] { if (!me->gone) me->fill(); });
    }
};

/* ---- Printers ----------------------------------------------------------------------------- */
struct Printer { Str name, state; };
static std::pair<Vec<Printer>, Str> printers()
{
    static const Re one("printer (\\S+) (?:is )?(\\w+)"), usual("system default destination: (\\S+)");
    Vec<Printer> out;
    Str standard;
    for (auto &line : lines_of(asked({ "lpstat", "-p", "-d" }))) {
        if (Match m = one.match(line)) {
            Str s = m[2], shown = s == "idle" ? "Ready" : s == "printing" ? "Printing" : s == "disabled" ? "Stopped" : upper(cut(s, 0, 1)) + lower(cut(s, 1));
            out.push_back({ m[1], shown });
            continue;
        }
        if (Match m = usual.match(line)) standard = m[1];
    }
    return { out, standard };
}

struct Printers : Pane {
    Ref<GtkListStore> store, jobs;
    GtkWidget *list = nullptr, *jobtree, *make_default, *cancel;
    bool real = false;
    guint timer = 0;

    void build() override
    {
        if (which("lpstat").empty()) { add(strong("Printing needs the cups-client package.")); return; }
        store = own(gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));         // name, status, default mark, icon
        list = tree(store, true);
        GtkTreeViewColumn *c = gtk_tree_view_column_new();
        gtk_tree_view_column_set_title(c, "Printer");
        auto *p = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_PIXBUF, { { "stock-size", GTK_ICON_SIZE_LARGE_TOOLBAR }, { "xpad", 4 }, { "ypad", 2 } });
        gtk_tree_view_column_pack_start(c, p, false); gtk_tree_view_column_add_attribute(c, p, "icon-name", 3);
        auto *x = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "ellipsize", PANGO_ELLIPSIZE_END } });
        gtk_tree_view_column_pack_start(c, x, true); gtk_tree_view_column_add_attribute(c, x, "text", 0); gtk_tree_view_column_set_expand(c, true);
        gtk_tree_view_append_column(GTK_TREE_VIEW(list), c);
        column(list, "Status", 1); column(list, "Default", 2, { { "xalign", .5 } });
        add(framed(list, 470, 150), true);
        jobs = own(gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));
        jobtree = tree(jobs, true);
        int n = 0;
        for (auto *h : { "Job", "Document owner", "Size" }) column(jobtree, h, n++, { { "ellipsize", PANGO_ELLIPSIZE_END } });
        GtkWidget *sj = framed(jobtree, 470, 90);
        make_default = button("Make Default", [this] { set_default(); }); cancel = button("Cancel Job", [this] { cancel_job(); });
        bool center = !which("system-config-printer").empty();
        Kids k{ make_default, nullptr };
        if (center) k.push_back(button("Add or Remove Printers…", [] { spawn({ "system-config-printer" }); }));
        add(hbox(k));
        add(strong("Waiting to print"));
        add(sj);
        add(hbox({ nullptr, button("Reload", [this] { fill(); }), cancel }));
        if (!center) add(small("To add a printer, install Print Center (the system-config-printer package)."));
        on(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), "changed", [this] { pick(); });
        on(gtk_tree_view_get_selection(GTK_TREE_VIEW(jobtree)), "changed", [this] { GtkTreeIter i; sensitive(cancel, selected(jobtree, &i)); });
        fill();
        timer = after_s(4, [this] { fill_jobs(); return true; });
    }
    void closed() override { ::stop(timer); }
    void fill()
    {
        auto [ps, standard] = printers();
        gtk_list_store_clear(store);
        for (auto &p : ps) gtk_list_store_insert_with_values(store, nullptr, -1, 0, p.name.c_str(), 1, p.state.c_str(), 2, p.name == standard ? "✓" : "", 3, "printer", -1);
        if (ps.empty()) gtk_list_store_insert_with_values(store, nullptr, -1, 0, "No printers are set up", 1, "", 2, "", 3, "printer", -1);
        real = !ps.empty();
        GtkTreeIter i;
        if (real && gtk_tree_model_get_iter_first(GTK_TREE_MODEL(store.p), &i)) gtk_tree_selection_select_iter(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), &i);
        pick(); fill_jobs();
    }
    void pick() { GtkTreeIter i; sensitive(make_default, selected(list, &i) && real && cell_text(GTK_TREE_MODEL(store.p), &i, 2).empty()); }
    void fill_jobs()
    {
        gtk_list_store_clear(jobs);
        for (auto &line : lines_of(asked({ "lpstat", "-o" }))) {
            Strs p = words_of(line);
            if (p.size() >= 3) gtk_list_store_insert_with_values(jobs, nullptr, -1, 0, p[0].c_str(), 1, p[1].c_str(), 2, (all_digits(p[2]) ? p[2] + " bytes" : p[2]).c_str(), -1);
        }
        sensitive(cancel, false);
    }
    void set_default()
    {
        GtkTreeIter i;
        if (!selected(list, &i) || !real) return;
        system({ "lpoptions", "-d", cell_text(GTK_TREE_MODEL(store.p), &i, 0) }, [me = Keep<Printers>(this)](int s, Str, Str e) {
            if (me->gone) return;
            if (!s) me->fill(); else alert(me->win, "The default printer could not be changed.", e);
        });
    }
    void cancel_job()
    {
        GtkTreeIter i;
        if (!selected(jobtree, &i)) return;
        system({ "cancel", cell_text(GTK_TREE_MODEL(jobs.p), &i, 0) }, [me = Keep<Printers>(this)](int s, Str, Str e) {
            if (me->gone) return;
            if (!s) me->fill_jobs(); else alert(me->win, "The job could not be cancelled.", e);
        });
    }
};

/* ---- Bluetooth ---------------------------------------------------------------------------- */
static const char *BLUEZ = "org.bluez", *ADAPTER = "org.bluez.Adapter1", *DEVICE = "org.bluez.Device1";

struct Device { Str path, alias, name, address, icon; bool paired = false, connected = false; };
struct Objects {
    Str adapter, title;                             // "" for none
    bool powered = false, discoverable = false;
    Vec<Device> devices;                            // of every adapter
};

struct Bluetooth : Pane {
    Ref<GDBusConnection> bus;
    Str adapter;
    std::set<Str> found;
    guint sub = 0, soon_id = 0;
    GtkWidget *state, *power, *seen, *list, *conn, *forget, *pair;
    Ref<GtkListStore> store;                        // icon, name, status, object path
    bool changing = false;

    void build() override
    {
        bus = own(g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr));
        state = strong("");
        power = gtk_switch_new(); gtk_widget_set_valign(power, GTK_ALIGN_CENTER); on(power, "notify::active", [this] { flip(); });
        seen = gtk_check_button_new_with_label("Let other devices find this computer"); on(seen, "toggled", [this] { discoverable(); });
        add(hbox({ themed_icon("pref-bluetooth", 32), state, nullptr, label("Bluetooth:"), power }, { .spacing = 10 }));
        add(seen);
        store = own(gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));
        list = tree(store, true);
        GtkTreeViewColumn *c = gtk_tree_view_column_new();
        gtk_tree_view_column_set_title(c, "Device");
        auto *p = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_PIXBUF, { { "stock-size", GTK_ICON_SIZE_LARGE_TOOLBAR }, { "xpad", 4 }, { "ypad", 2 } });
        gtk_tree_view_column_pack_start(c, p, false); gtk_tree_view_column_add_attribute(c, p, "icon-name", 0);
        auto *x = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "ellipsize", PANGO_ELLIPSIZE_END } });
        gtk_tree_view_column_pack_start(c, x, true); gtk_tree_view_column_add_attribute(c, x, "text", 1); gtk_tree_view_column_set_expand(c, true);
        gtk_tree_view_append_column(GTK_TREE_VIEW(list), c);
        column(list, "Status", 2);
        add(framed(list, 460, 190), true);
        conn = button("Connect", [this] { connect_device(); }); forget = button("Forget", [this] { forget_device(); }); pair = button("Pair", [this] { pair_device(); });
        GtkWidget *setup = !which("blueman-manager").empty() ? button("Set Up New Device…", [] { spawn({ "blueman-manager" }); }) : button("Search for Devices", [this] { scan(); });
        add(hbox({ setup, nullptr, forget, pair, conn }));
        on(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), "changed", [this] { pick(); });
        if (bus.p) sub = g_dbus_connection_signal_subscribe(bus, BLUEZ, "org.freedesktop.DBus.Properties", "PropertiesChanged", nullptr, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
                                                            [](GDBusConnection *, const char *, const char *, const char *, const char *, GVariant *, gpointer d) { ((Bluetooth *)d)->soon(); }, this, nullptr);
        fill();
    }
    void closed() override
    {
        if (bus.p && sub) g_dbus_connection_signal_unsubscribe(bus, sub);
        ::stop(soon_id);
        if (!adapter.empty() && !found.empty()) call(adapter, ADAPTER, "StopDiscovery");
    }
    void soon() { if (!soon_id && !gone) soon_id = after(300, [this] { soon_id = 0; fill(); }); }

    Objects objects()
    {
        Objects o;
        if (!bus.p) return o;
        GVariant *r = g_dbus_connection_call_sync(bus, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", nullptr, G_VARIANT_TYPE("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
        if (!r) return o;
        GVariantIter *all;
        g_variant_get(r, "(a{oa{sa{sv}}})", &all);
        const char *path;
        GVariant *faces;
        while (g_variant_iter_next(all, "{&o@a{sa{sv}}}", &path, &faces)) {
            auto text = [](GVariant *d, const char *k) { const char *s = nullptr; return g_variant_lookup(d, k, "&s", &s) ? Str(s) : Str(); };
            auto flag = [](GVariant *d, const char *k) { gboolean b = false; g_variant_lookup(d, k, "b", &b); return (bool)b; };
            if (GVariant *a = g_variant_lookup_value(faces, ADAPTER, G_VARIANT_TYPE_VARDICT)) {
                if (o.adapter.empty()) {
                    o.adapter = path; o.title = text(a, "Alias"); if (o.title.empty()) o.title = text(a, "Name");
                    o.powered = flag(a, "Powered"); o.discoverable = flag(a, "Discoverable");
                }
                g_variant_unref(a);
            }
            if (GVariant *d = g_variant_lookup_value(faces, DEVICE, G_VARIANT_TYPE_VARDICT)) {
                o.devices.push_back({ path, text(d, "Alias"), text(d, "Name"), text(d, "Address"), text(d, "Icon"), flag(d, "Paired"), flag(d, "Connected") });
                g_variant_unref(d);
            }
            g_variant_unref(faces);
        }
        g_variant_iter_free(all);
        g_variant_unref(r);
        return o;
    }
    void call(const Str &path, const char *face, const Str &method, GVariant *args = nullptr, std::function<void()> done = nullptr)
    {
        if (!bus.p) return;
        struct Call { Keep<Bluetooth> me; Str method; std::function<void()> done; };
        int wait = method == "Pair" || method == "Connect" ? 60000 : 5000;
        g_dbus_connection_call(bus, BLUEZ, path.c_str(), face, method.c_str(), args, nullptr, G_DBUS_CALL_FLAGS_NONE, wait, nullptr, [](GObject *o, GAsyncResult *res, gpointer d) {
            std::unique_ptr<Call> c((Call *)d);
            Err e;
            GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), res, &e);
            if (r) g_variant_unref(r);
            if (e && !c->me->gone) {
                Str msg = strip(split(e.text(), ":").back());
                alert(c->me->win, "Bluetooth didn't do that.", msg + (c->method == "Pair" ? ". Pairing some devices needs Bluetooth Setup (the blueman package)." : ""));
            }
            if (c->done) c->done();
            c->me->soon();
        }, new Call{ Keep<Bluetooth>(this), method, std::move(done) });
    }
    void set_prop(const Str &path, const char *face, const char *name, bool v)
    {
        if (dry()) { printf("would set %s %s %s\n", path.c_str(), name, v ? "true" : "false"); fflush(stdout); return; }
        call(path, "org.freedesktop.DBus.Properties", "Set", g_variant_new("(ssv)", face, name, g_variant_new_boolean(v)));
    }
    void fill()
    {
        Objects o = objects();
        changing = true;
        adapter = o.adapter;
        if (adapter.empty()) {
            set_label(state, bus.p ? "No Bluetooth hardware was found" : "Bluetooth isn't available");
            for (auto *x : { power, seen, list }) sensitive(x, false);
        } else {
            set_label(state, o.title.empty() ? "Bluetooth" : o.title);
            sensitive(power, true); gtk_switch_set_active(GTK_SWITCH(power), o.powered);
            sensitive(seen, o.powered); set_active(seen, o.discoverable);
            sensitive(list, o.powered);
        }
        Str keep = chosen();
        gtk_list_store_clear(store);
        std::stable_sort(o.devices.begin(), o.devices.end(), [](auto &a, auto &b) { return a.paired != b.paired ? a.paired : fold(a.alias) < fold(b.alias); });
        for (auto &d : o.devices) {
            if (adapter.empty() || !d.path.starts_with(adapter + "/") || (!d.paired && !found.count(d.path))) continue;
            Str name = !d.alias.empty() ? d.alias : !d.name.empty() ? d.name : !d.address.empty() ? d.address : "?";
            GtkTreeIter i;
            gtk_list_store_insert_with_values(store, &i, -1, 0, d.icon.empty() ? "bluetooth" : d.icon.c_str(), 1, name.c_str(), 2, d.connected ? "Connected" : d.paired ? "Paired" : "Not paired", 3, d.path.c_str(), -1);
            if (d.path == keep) gtk_tree_selection_select_iter(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), &i);
        }
        changing = false;
        pick();
    }
    Str cell(int col) { GtkTreeIter i; return selected(list, &i) ? cell_text(GTK_TREE_MODEL(store.p), &i, col) : ""; }
    Str chosen() { return cell(3); }
    void pick()
    {
        Str status = cell(2);
        sensitive(forget, !status.empty() && status != "Not paired"); sensitive(pair, status == "Not paired");
        sensitive(conn, !status.empty() && status != "Not paired"); gtk_button_set_label(GTK_BUTTON(conn), status == "Connected" ? "Disconnect" : "Connect");
    }
    void flip() { if (!changing && !adapter.empty()) set_prop(adapter, ADAPTER, "Powered", gtk_switch_get_active(GTK_SWITCH(power))); }
    void discoverable() { if (!changing && !adapter.empty()) set_prop(adapter, ADAPTER, "Discoverable", active(seen)); }
    void scan()
    {
        if (adapter.empty()) return;
        if (dry()) { printf("would search for devices\n"); fflush(stdout); return; }
        call(adapter, ADAPTER, "StartDiscovery");
        for (auto &d : objects().devices) found.insert(d.path);
        after_s(3, [me = Keep<Bluetooth>(this)] {
            if (me->gone) return;
            for (auto &d : me->objects().devices) me->found.insert(d.path);
            me->fill();
        });
    }
    void connect_device()
    {
        Str p = chosen();
        if (p.empty()) return;
        bool on = cell(2) == "Connected";
        if (dry()) { printf("would %s %s\n", on ? "disconnect" : "connect", p.c_str()); fflush(stdout); return; }
        call(p, DEVICE, on ? "Disconnect" : "Connect");
    }
    void pair_device()
    {
        Str p = chosen();
        if (!p.empty() && !dry()) call(p, DEVICE, "Pair", nullptr, [me = Keep<Bluetooth>(this), p] { me->set_prop(p, DEVICE, "Trusted", true); });
    }
    void forget_device()
    {
        Str p = chosen(), name = cell(1);
        if (p.empty()) return;
        alert(win, "Forget “" + name + "”?", "You will have to pair it again to use it.", { .buttons = { "Cancel", "Forget" } }, [me = Keep<Bluetooth>(this), p](Str b) {
            if (b != "Forget" || me->gone) return;
            if (dry()) { printf("would forget %s\n", p.c_str()); fflush(stdout); return; }
            me->call(me->adapter, ADAPTER, "RemoveDevice", g_variant_new("(o)", p.c_str()));
        });
    }
};

/* ---- Universal Access --------------------------------------------------------------------- */
struct UniversalAccess : Pane {
    static inline const Rows POINTER = { { "24", "Normal" }, { "32", "Large" }, { "48", "Larger" }, { "64", "Largest" } };

    void build() override
    {
        GtkWidget *nb = gtk_notebook_new(); size(nb, 500, -1);
        for (auto [title, fn] : { std::pair{ "Seeing", &UniversalAccess::seeing }, { "Hearing", &UniversalAccess::hearing }, { "Keyboard", &UniversalAccess::keyboard }, { "Mouse", &UniversalAccess::mouse } }) {
            GtkWidget *box = vbox({}, { .spacing = 10, .margin = 16 });
            (this->*fn)(box);
            gtk_notebook_append_page(GTK_NOTEBOOK(nb), box, gtk_label_new(title));
        }
        add(nb, true);
    }
    void go_to(GtkWidget *box, const Vec<std::pair<const char *, const char *>> &buttons)
    {
        Kids k{ nullptr };
        for (auto &[text, pane] : buttons) k.push_back(button(text, [this, pane = pane] { after(0, [w = Keep<Prefs>(win), pane] { if (!w->gone) w->open_pane(pane); }); }));
        pack(box, hbox(k));
    }
    void seeing(GtkWidget *box)
    {
        form(box);
        row("Text and controls:", { pop("appearance", "dpi", { { "96", "Normal" }, { "108", "A little larger" }, { "120", "Large (125%)" }, { "144", "Larger (150%)" }, { "192", "Double (200%)" } }) });
        row("Pointer:", { pop("appearance", "cursor_size", POINTER) });
        bool hc = is_dir("/usr/share/themes/HighContrast");
        if (hc) {
            GtkWidget *b = gtk_check_button_new_with_label("Use high contrast");
            follow(b, [b] { set_active(b, conf.text("appearance", "theme") == "HighContrast"); });
            on(b, "toggled", [this, b] { put("appearance", "theme", active(b) ? "HighContrast" : ""); });
            row("Contrast:", { b });
        }
        row("Motion:", { check("appearance", "animations", "Reduce motion: no zooming, sliding, genie or closing effects", true) });
        if (!hc) pack(box, small("High contrast needs the gnome-themes-extra package."));
    }
    void hearing(GtkWidget *box)
    {
        form(box);
        row("Alerts:", { check("sound", "event_sounds", "Play sounds for alerts and actions") });
        row(nullptr, { check("notifications", "sound", "Play a sound with notifications") });
        go_to(box, { { "Sound Preferences…", "sound" }, { "Notifications…", "notifications" } });
    }
    void keyboard(GtkWidget *box)
    {
        form(box);
        GtkWidget *st = check("access", "sticky_keys", "Sticky Keys: press Shift, Control, Alt or Super one at a time");
        GtkWidget *beep = check("access", "sticky_beep", "Beep when a key is held"); margins(beep, 18, -1, -1, -1);
        while_ticked(st, [beep](bool on) { sensitive(beep, on); });
        row(nullptr, { vbox({ st, beep, note("Press a modifier twice to keep it down until you press it again.", 56) }, { .spacing = 4 }) });
        GtkWidget *sl = check("access", "slow_keys", "Slow Keys: a key must be held before it counts");
        Slide d = slide("access", "slow_delay", 100, 1500, 50, { .left = "Short", .right = "Long", .width = 200 });
        GtkWidget *bo = check("access", "bounce_keys", "Ignore quick repeated presses of the same key");
        Slide d2 = slide("access", "bounce_delay", 100, 1500, 50, { .left = "Short", .right = "Long", .width = 200 });
        while_ticked(sl, [d](bool on) { sensitive(d, on); }); while_ticked(bo, [d2](bool on) { sensitive(d2, on); });
        row(nullptr, { vbox({ sl, d.box }, { .spacing = 4 }) }); row(nullptr, { vbox({ bo, d2.box }, { .spacing = 4 }) });
        go_to(box, { { "Keyboard Preferences…", "keyboard" } });
    }
    void mouse(GtkWidget *box)
    {
        form(box);
        GtkWidget *mk_ = check("access", "mouse_keys", "Mouse Keys: move the pointer with the number pad");
        Slide sp = slide("access", "mouse_speed", 2, 40, 1, { .left = "Slow", .right = "Fast", .width = 220 });
        while_ticked(mk_, [sp](bool on) { sensitive(sp, on); });
        row(nullptr, { vbox({ mk_, small("8, 2, 4 and 6 move it; 5 clicks; 0 holds the button down.") }, { .spacing = 4 }) }); row("Top speed:", { sp.box });
        row("Pointer size:", { pop("appearance", "cursor_size", POINTER) });
        go_to(box, { { "Mouse Preferences…", "mouse" } });
    }
};

/* ---- Sharing -------------------------------------------------------------------------------- */
struct Sharing : Pane {
    GtkWidget *name, *about;
    Ref<GtkListStore> store;                        // on, service, what it does, key
    std::map<Str, bool> possible;
    Str cups;

    void build() override
    {
        name = label(host_name(), "aqua-strong", { .select = true });
        add(hbox({ label("Computer name:"), name, nullptr, button("Change…", [this] { rename(); }) }, { .spacing = 8 }));
        add(small("Other computers on your network can reach this one at " + host_name() + ".local"));
        line();
        store = own(gtk_list_store_new(4, G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));
        GtkWidget *t = tree(store, true);
        toggle_column(t, "On", 0, [this](GtkTreeIter i) { toggled(i); });
        column(t, "Service", 1, { { "ypad", 3 } });
        GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(t));
        on(sel, "changed", [this, t] { GtkTreeIter i; if (selected(t, &i)) set_label(about, cell_text(GTK_TREE_MODEL(store.p), &i, 2)); });
        add(framed(t, 460, 90));
        about = note("", 64); size(about, -1, 54); add(about);
        fill();
        GtkTreeIter first;
        if (gtk_tree_model_get_iter_first(GTK_TREE_MODEL(store.p), &first)) gtk_tree_selection_select_iter(sel, &first);
    }
    // Debian calls the service "ssh", Gentoo "sshd"; without systemd it is OpenRC's to run
    static Str ssh_name() { return which("emerge").empty() ? "ssh" : "sshd"; }
    void fill()
    {
        gtk_list_store_clear(store); possible.clear();
        auto add_row = [this](const char *key, const char *title, bool on, const Str &text, bool can) {
            gtk_list_store_insert_with_values(store, nullptr, -1, 0, (gboolean)on, 1, title, 2, text.c_str(), 3, key, -1); possible[key] = can;
        };
        bool ssh = exists("/usr/sbin/sshd"), on_ssh = false;
        if (ssh) on_ssh = is_dir("/run/systemd/system") ? strip(asked({ "systemctl", "is-active", ssh_name() })) == "active"
                                                        : asked({ "rc-service", ssh_name(), "status" }).find("started") != Str::npos;
        add_row("ssh", "Remote Login", on_ssh, ssh ? "Lets people with an account here log in from other computers with “ssh " + env("USER", "you") + "@" + host_name() + ".local”."
                                                    : "Install the openssh-server package to allow logging in from other computers.", ssh);
        cups = which("cupsctl");
        for (auto *p : { "/usr/sbin/cupsctl", "/sbin/cupsctl" }) if (cups.empty() && exists(p)) cups = p;
        if (!cups.empty()) add_row("printers", "Printer Sharing", has(asked({ cups }), "_share_printers=1"), "Lets other computers on your network use the printers connected to this one.", true);
    }
    void toggled(GtkTreeIter i)
    {
        auto *m = GTK_TREE_MODEL(store.p);
        Str k = cell_text(m, &i, 3);
        bool want = !cell_flag(m, &i, 0);
        if (!possible[k]) return;
        Str n = ssh_name();
        Strs remote = is_dir("/run/systemd/system") ? Strs{ "pkexec", "systemctl", want ? "enable" : "disable", "--now", n }
                                                    : Strs{ "pkexec", "sh", "-c", want ? "rc-update add " + n + " default; rc-service " + n + " start"
                                                                                       : "rc-update del " + n + " default; rc-service " + n + " stop" };
        Strs cmd = k == "ssh" ? remote : Strs{ "pkexec", cups, want ? "--share-printers" : "--no-share-printers" };          // polkit asks for an administrator
        Str row = take(gtk_tree_model_get_string_from_iter(m, &i));
        system(cmd, [me = Keep<Sharing>(this)](int s, Str, Str e) {
            if (me->gone) return;
            if (!s) me->fill(); else { Str why = strip(e); alert(me->win, "That could not be changed.", why.empty() ? "An administrator's password is needed." : why); }
        });
        GtkTreeIter again;
        if (dry() && gtk_tree_model_get_iter_from_string(m, &again, row.c_str())) gtk_list_store_set(store, &again, 0, (gboolean)want, -1);
    }
    void rename()
    {
        ask_text(win, "Name of this computer on the network:", { .value = host_name(), .ok = "Change", .secret = false, .detail = "Letters, digits and hyphens." }, [me = Keep<Sharing>(this)](Str typed) {
            Str t = name_typed(typed);
            if (t.empty() || t == host_name()) return;
            system({ "hostnamectl", "set-hostname", t }, [me, t](int s, Str, Str e) {
                if (me->gone) return;
                if (s) alert(me->win, "The name could not be changed.", e); else set_label(me->name, t);
            });
        });
    }
};

Infos more_panes()
{
    return { { "bluetooth", "Bluetooth", "pref-bluetooth", "wireless headphones keyboard mouse pair devices", make<Bluetooth> },
             { "international", "International", "pref-international", "language region locale formats date number currency translation", make<International> },
             { "notifications", "Notifications", "pref-notifications", "alerts banners bubbles do not disturb quiet messages", make<Notifications> },
             { "printers", "Printers", "pref-printers", "print printer paper queue cups default scanner", make<Printers> },
             { "sharing", "Sharing", "pref-sharing", "computer name hostname ssh remote login printer sharing network address", make<Sharing> },
             { "access", "Universal Access", "pref-access", "accessibility seeing hearing contrast larger pointer sticky slow bounce mouse keys motion zoom disability", make<UniversalAccess> } };
}
}
