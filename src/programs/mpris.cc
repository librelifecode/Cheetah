/* Player on the session bus: see mpris.h. */
#include "mpris.h"
#include "webvideo.h"

static const char *XML = "<node><interface name='org.mpris.MediaPlayer2'><method name='Raise'/><method name='Quit'/><property name='CanQuit' type='b' access='read'/><property name='CanRaise' type='b' access='read'/><property name='HasTrackList' type='b' access='read'/><property name='Identity' type='s' access='read'/><property name='DesktopEntry' type='s' access='read'/><property name='SupportedUriSchemes' type='as' access='read'/><property name='SupportedMimeTypes' type='as' access='read'/></interface>\n"
    "<interface name='org.mpris.MediaPlayer2.Player'><method name='Next'/><method name='Previous'/><method name='Pause'/><method name='PlayPause'/><method name='Stop'/><method name='Play'/><method name='Seek'><arg type='x' direction='in'/></method><method name='SetPosition'><arg type='o' direction='in'/><arg type='x' direction='in'/></method><method name='OpenUri'><arg type='s' direction='in'/></method><signal name='Seeked'><arg type='x'/></signal>\n"
    "<property name='PlaybackStatus' type='s' access='read'/><property name='Rate' type='d' access='read'/><property name='Metadata' type='a{sv}' access='read'/><property name='Volume' type='d' access='readwrite'/><property name='Position' type='x' access='read'/><property name='MinimumRate' type='d' access='read'/><property name='MaximumRate' type='d' access='read'/><property name='CanGoNext' type='b' access='read'/><property name='CanGoPrevious' type='b' access='read'/><property name='CanPlay' type='b' access='read'/><property name='CanPause' type='b' access='read'/><property name='CanSeek' type='b' access='read'/><property name='CanControl' type='b' access='read'/></interface></node>";
static const char *PATH = "/org/mpris/MediaPlayer2", *PLAYER = "org.mpris.MediaPlayer2.Player";

static GVariant *text(const Str &s) { return g_variant_new_string(valid(s).c_str()); }
static GVariant *texts(const Strs &v) { GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("as")); for (auto &s : v) g_variant_builder_add(&b, "s", valid(s).c_str()); return g_variant_builder_end(&b); }

const GDBusInterfaceVTable Mpris::TABLE = {
    [](GDBusConnection *, const char *, const char *, const char *, const char *method, GVariant *args, GDBusMethodInvocation *inv, gpointer d) {
        try { ((Mpris *)d)->call(method, args); } catch (const std::exception &e) { complain("mpris", e.what()); }
        g_dbus_method_invocation_return_value(inv, nullptr);
    },
    [](GDBusConnection *, const char *, const char *, const char *iface, const char *name, GError **e, gpointer d) {
        GVariant *v = ((Mpris *)d)->get(name);
        if (!v) g_set_error(e, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "Unable to retrieve property %s.%s", iface, name);
        return v;
    },
    [](GDBusConnection *, const char *, const char *, const char *iface, const char *name, GVariant *v, GError **e, gpointer d) -> gboolean {
        auto *w = ((Mpris *)d)->ways.window();
        if (w && View(name) == "Volume") { w->loudness(g_variant_get_double(v)); return true; }
        g_set_error(e, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "Unable to set property %s.%s", iface, name);
        return false;
    }, {}
};

Mpris::Mpris(Ways w) : ways(std::move(w)), bus(own(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr)))
{
    if (!bus) return;
    GDBusNodeInfo *n = g_dbus_node_info_new_for_xml(XML, nullptr);
    for (auto **i = n->interfaces; *i; i++) g_dbus_connection_register_object(bus, PATH, *i, &TABLE, this, nullptr, nullptr);
    g_dbus_node_info_unref(n);
    g_bus_own_name_on_connection(bus, "org.mpris.MediaPlayer2.cheetah", G_BUS_NAME_OWNER_FLAGS_NONE, nullptr, nullptr, nullptr, nullptr);
}

Vec<std::pair<const char *, GVariant *>> Mpris::values()
{
    Playing *w = ways.window();
    bool on = w && !w->uri().empty(), some = w && w->any();
    GVariantBuilder m;
    g_variant_builder_init(&m, G_VARIANT_TYPE("a{sv}"));
    if (on) {
        g_variant_builder_add(&m, "{sv}", "mpris:trackid", g_variant_new_object_path("/org/cheetah/Player/track"));
        g_variant_builder_add(&m, "{sv}", "xesam:title", text(w->title()));
        g_variant_builder_add(&m, "{sv}", "xesam:url", text(webvideo::plain(w->uri())));
        if (w->length()) g_variant_builder_add(&m, "{sv}", "mpris:length", g_variant_new_int64(w->length() / 1000));
        if (Str s = w->artist(); !s.empty()) g_variant_builder_add(&m, "{sv}", "xesam:artist", texts({ s }));
        if (Str s = w->album(); !s.empty()) g_variant_builder_add(&m, "{sv}", "xesam:album", text(s));
        if (Str s = w->cover(); !s.empty()) g_variant_builder_add(&m, "{sv}", "mpris:artUrl", text(s));
    }
    Str want = w ? w->wants() : "stopped";
    want[0] = g_ascii_toupper(want[0]);
    auto yes = [](bool b) { return g_variant_new_boolean(b); };
    return { { "PlaybackStatus", text(want) }, { "Metadata", g_variant_builder_end(&m) }, { "Volume", g_variant_new_double(w ? w->loudness() : 0) }, { "CanGoNext", yes(some) }, { "CanGoPrevious", yes(some) },
             { "CanPlay", yes(some) }, { "CanPause", yes(some) }, { "CanSeek", yes(on) }, { "Rate", g_variant_new_double(w ? w->speed() : 1) } };
}

GVariant *Mpris::get(View n)
{
    if (n == "Position") { Playing *w = ways.window(); return g_variant_new_int64(w && !w->uri().empty() ? w->position() / 1000 : 0); }
    if (n == "CanQuit" || n == "CanRaise" || n == "CanControl") return g_variant_new_boolean(true);
    if (n == "Identity") return g_variant_new_string("Player");
    if (n == "DesktopEntry") return g_variant_new_string("org.cheetah.Player");
    if (n == "SupportedUriSchemes") return texts({ "file", "http", "https" });
    if (n == "MinimumRate") return g_variant_new_double(.5);
    if (n == "MaximumRate") return g_variant_new_double(2);
    GVariant *out = nullptr;
    for (auto &[k, v] : values()) if (n == k) out = v; else g_variant_unref(g_variant_ref_sink(v));
    return out;                                                         // HasTrackList and SupportedMimeTypes have never been answered
}

void Mpris::call(View m, GVariant *args)
{
    Playing *w = ways.window();
    gint64 n = 0;
    if (m == "Quit") ways.quit();
    else if (m == "OpenUri") {
        const char *u;
        g_variant_get(args, "(&s)", &u);
        Str p = path_of_uri(u);
        ways.open(p.empty() ? Str(u) : p);
    } else if (!w) return;
    else if (m == "Raise") w->raise();
    else if (m == "PlayPause") w->play_pause();
    else if (m == "Play") { if (w->wants() != "playing") w->play_pause(); }
    else if (m == "Pause") { if (w->wants() == "playing") w->play_pause(); }
    else if (m == "Stop") w->halt();
    else if (m == "Next") w->next();
    else if (m == "Previous") w->previous();
    else if (m == "Seek") { g_variant_get(args, "(x)", &n); w->jump((double)w->position() + (double)n * 1000); }
    else if (m == "SetPosition") { const char *track; g_variant_get(args, "(&ox)", &track, &n); w->jump((double)n * 1000); }
}

void Mpris::changed()
{
    if (!bus) return;
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
    for (auto &[k, v] : values()) g_variant_builder_add(&b, "{sv}", k, v);
    GVariant *v = g_variant_ref_sink(g_variant_builder_end(&b));
    Str k = take(g_variant_print(v, false));
    if (k != last) {
        last = k;
        g_dbus_connection_emit_signal(bus, nullptr, PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged", g_variant_new("(s@a{sv}@as)", PLAYER, v, texts({})), nullptr);
    }
    g_variant_unref(v);
}

void Mpris::seeked(int64_t ns) { if (bus) g_dbus_connection_emit_signal(bus, nullptr, PATH, PLAYER, "Seeked", g_variant_new("(x)", std::max<gint64>(0, ns) / 1000), nullptr); }
