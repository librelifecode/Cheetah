/* Installed applications: see appdb.h. */
#include "appdb.h"
#include "iconthemes.h"

#include <gio/gdesktopappinfo.h>

namespace appdb {
struct Kind { const char *name, *icon; std::set<Str> want; };
static const Vec<Kind> CATEGORIES = { { "Accessories", "applications-accessories", { "Utility" } }, { "Development", "applications-development", { "Development" } }, { "Education", "applications-science", { "Education", "Science" } },
    { "Games", "applications-games", { "Game" } }, { "Graphics", "applications-graphics", { "Graphics" } }, { "Internet", "applications-internet", { "Network" } },
    { "Multimedia", "applications-multimedia", { "AudioVideo", "Audio", "Video" } }, { "Office", "applications-office", { "Office" } },
    { "System", "applications-system", { "System", "Settings" } }, { "Other", "applications-other", {} } };

const Strs UTILITIES = { "org.cheetah.Terminal.desktop", "org.cheetah.ProcessViewer.desktop", "org.cheetah.DiskUsage.desktop", "org.gnome.Logs.desktop", "org.gnome.DiskUtility.desktop", "hardinfo2.desktop",
    "org.gnome.Nettool.desktop", "gnome-nettool.desktop", "system-config-printer.desktop", "org.cheetah.Grab.desktop", "org.cheetah.KeyCaps.desktop", "org.cheetah.Expander.desktop" };
static const std::set<Str> UTIL_CATS = { "System", "Settings", "Monitor", "TerminalEmulator", "HardwareSettings", "PackageManager", "FileTools", "Archiving" };
static const std::set<Str> TOP = { "org.cheetah.Finder.desktop", "org.cheetah.Preferences.desktop", "org.cheetah.Launchpad.desktop", "org.gnome.Chess.desktop" };

static bool any(const Strs &cats, const std::set<Str> &want) { for (auto &c : cats) if (want.count(c)) return true; return false; }
static Str or_empty(const char *s) { return s ? s : ""; }

Str id_of(GAppInfo *a) { return or_empty(g_app_info_get_id(a)); }
Str name_of(GAppInfo *a) { return or_empty(g_app_info_get_name(a)); }
Str executable_of(GAppInfo *a) { return or_empty(g_app_info_get_executable(a)); }
Str categories_of(GAppInfo *a) { return G_IS_DESKTOP_APP_INFO(a) ? or_empty(g_desktop_app_info_get_categories(G_DESKTOP_APP_INFO(a))) : ""; }
Str generic_name_of(GAppInfo *a) { return G_IS_DESKTOP_APP_INFO(a) ? or_empty(g_desktop_app_info_get_generic_name(G_DESKTOP_APP_INFO(a))) : ""; }
Strs keywords_of(GAppInfo *a)
{
    Strs out;
    if (G_IS_DESKTOP_APP_INFO(a)) for (auto *const *k = g_desktop_app_info_get_keywords(G_DESKTOP_APP_INFO(a)); k && *k; k++) out.push_back(*k);
    return out;
}

Str category(GAppInfo *a)
{
    Str id = id_of(a);
    if (TOP.count(id)) return "";
    if (has(UTILITIES, id)) return "Utilities";
    Strs cats = split(categories_of(a), ";");
    if (has(cats, "Game")) return "Games";
    if (any(cats, UTIL_CATS)) return "Utilities";
    return "";
}

Str base(const Str &id) { return id.ends_with(".desktop") ? id.substr(0, id.size() - 8) : id; }

AppDB::AppDB()
{
    monitor = own(g_app_info_monitor_get());
    on(monitor.p, "changed", [this] { reload(); });
    load();
}

void AppDB::reload()
{
    load();
    iconthemes::browser(); gtk_icon_theme_rescan_if_needed(gtk_icon_theme_get_default());       // there may be another default web browser
    for (auto &l : Vec<std::pair<int, std::function<void()>>>(listeners)) l.second();
}

int AppDB::listen(std::function<void()> fn) { listeners.emplace_back(++last, std::move(fn)); return last; }
void AppDB::unlisten(int id) { std::erase_if(listeners, [&](auto &l) { return l.first == id; }); }

void AppDB::load()
{
    by_id.clear(); ids.clear(); by_class.clear();
    GList *all = g_app_info_get_all();
    for (GList *l = all; l; l = l->next) {
        Entry a = own(G_APP_INFO(l->data));
        Str i = id_of(a);
        if (i.empty()) continue;
        if (auto [it, fresh] = ids.emplace(i, by_id.size()); fresh) by_id.emplace_back(i, a); else by_id[it->second].second = a;
    }
    g_list_free(all);
    /* the visible entries win over hidden helpers with the same names */
    for (bool shown : { true, false }) for (auto &[id, a] : by_id) {
        if ((bool)g_app_info_should_show(a) != shown) continue;
        Str b = base(id), exe = base_name(executable_of(a));
        const char *wm = G_IS_DESKTOP_APP_INFO(a.p) ? g_desktop_app_info_get_startup_wm_class(G_DESKTOP_APP_INFO(a.p)) : nullptr;
        Strs keys{ or_empty(wm), b };
        if (std::count(b.begin(), b.end(), '.') >= 2) keys.push_back(split(b, ".").back());
        if (!has(Strs{ "sh", "env", "python3", "flatpak", "snap" }, exe)) keys.push_back(exe);
        for (auto &k : keys) if (!k.empty()) by_class.emplace(lower(k), a);
    }
}

Vec<Entry> AppDB::visible() const
{
    Vec<std::pair<Str, Entry>> v;
    for (auto &x : by_id) if (g_app_info_should_show(x.second)) v.emplace_back(lower(name_of(x.second)), x.second);
    std::stable_sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.first < b.first; });
    Vec<Entry> out;
    for (auto &x : v) out.push_back(x.second);
    return out;
}

Vec<Group> AppDB::categories() const
{
    Vec<Group> out;
    for (auto &k : CATEGORIES) out.push_back({ k.name, k.icon, {} });
    for (auto &a : visible()) {
        Strs cats = split(categories_of(a), ";");
        for (size_t i = 0; i < CATEGORIES.size(); i++) if (CATEGORIES[i].want.empty() || any(cats, CATEGORIES[i].want)) { out[i].apps.push_back(a); break; }
    }
    std::erase_if(out, [](auto &g) { return g.apps.empty(); });
    return out;
}

GAppInfo *AppDB::get(const Str &id) const
{
    for (auto &k : { id, id + ".desktop" }) if (auto it = ids.find(k); it != ids.end()) return by_id[it->second].second;
    return nullptr;
}

GAppInfo *AppDB::match(const Str &res_class, const Str &res_name) const
{
    for (auto &k : { res_name, res_class }) if (!k.empty()) if (auto it = by_class.find(lower(k)); it != by_class.end()) return it->second;
    auto it = by_class.find(swap_all(lower(res_class), " ", "-"));
    return it != by_class.end() ? it->second.p : nullptr;
}

Vec<Entry> AppDB::search(const Str &text) const
{
    Str t = strip(lower(text));
    if (t.empty()) return {};
    struct Hit { int s; Str n; Entry a; };
    Vec<Hit> hits;
    for (auto &a : visible()) {
        Str n = lower(name_of(a)), g = lower(generic_name_of(a)), k = lower(join(" ", keywords_of(a))), exe = lower(base_name(executable_of(a)));
        Strs w = words_of(n);
        int s = n.starts_with(t) ? 0 : std::any_of(w.begin(), w.end(), [&](auto &x) { return x.starts_with(t); }) ? 1 : has(n, t) ? 2 : exe.starts_with(t) ? 3 : has(g, t) || has(k, t) ? 4 : -1;
        if (s >= 0) hits.push_back({ s, n, a });
    }
    std::stable_sort(hits.begin(), hits.end(), [](auto &a, auto &b) { return std::tie(a.s, a.n) < std::tie(b.s, b.n); });
    Vec<Entry> out;
    for (auto &h : hits) out.push_back(h.a);
    return out;
}

AppDB &db() { static AppDB *d = new AppDB; return *d; }

static Ref<GAppLaunchContext> context()
{
    auto *ctx = gdk_display_get_app_launch_context(gdk_display_get_default());
    gdk_app_launch_context_set_timestamp(ctx, gtk_get_current_event_time());
    for (auto *v : { "CHEETAH_SESSION_PID", "DESKTOP_AUTOSTART_ID" }) g_app_launch_context_unsetenv(G_APP_LAUNCH_CONTEXT(ctx), v);
    return own(G_APP_LAUNCH_CONTEXT(ctx));
}

bool launch(GAppInfo *a, const Strs &files)
{
    Strs uris;
    for (auto &f : files) uris.push_back(has(f, "://") ? f : uri_of(f));
    return launch_uris(a, uris);
}

/* Start an app with startup notification; remembers it as recent. */
bool launch_uris(GAppInfo *a, const Strs &uris)
{
    auto ctx = context();
    Err e;
    GList *l = nullptr;
    for (auto &u : uris) l = g_list_append(l, (gpointer)u.c_str());
    bool ok = l ? g_app_info_launch_uris(a, l, ctx, &e) : g_app_info_launch(a, nullptr, ctx, &e);
    g_list_free(l);
    if (!ok) { g_print("could not launch %s: %s\n", name_of(a).c_str(), e.text().c_str()); return false; }
    if (Str id = id_of(a); !id.empty()) remember(id);
    return true;
}

/* The entry of the program's own menu that makes another window. Private windows are not what is meant. */
Str window_action(const Strs &actions)
{
    std::map<Str, Str> have;
    for (auto &a : actions) have[swap_all(swap_all(lower(a), "-", ""), "_", "")] = a;
    for (auto *k : { "newwindow", "newemptywindow", "openwindow", "new" }) if (have.count(k)) return have[k];
    return "";
}

Str window_action(GAppInfo *a)
{
    Strs v;
    if (G_IS_DESKTOP_APP_INFO(a)) for (auto *const *x = g_desktop_app_info_list_actions(G_DESKTOP_APP_INFO(a)); x && *x; x++) v.push_back(*x);
    return window_action(v);
}

bool new_window(GAppInfo *a)
{
    Str act = window_action(a);
    if (act.empty()) return launch(a);
    g_desktop_app_info_launch_action(G_DESKTOP_APP_INFO(a), act.c_str(), context()); remember(id_of(a));
    return true;
}

static Strs recent_ids() { Strs v = split(conf.text("session", "recent_apps"), ";"); std::erase(v, ""); return v; }

Vec<Entry> recent()
{
    Vec<Entry> out;
    for (auto &i : recent_ids()) if (auto *a = db().get(i)) out.push_back(a);
    return out;
}

void remember(const Str &id)
{
    if (id.starts_with("org.cheetah.Finder")) return;
    Strs old = recent_ids(), now{ id };
    for (auto &i : old) if (i != id) now.push_back(i);
    if (now.size() > 30) now.resize(30);
    if (now != old) conf.set("session", "recent_apps", join(";", now));
}

Entry default_for(View kind)
{
    if (kind == "web") { auto a = own(g_app_info_get_default_for_uri_scheme("https")); return a ? a : own(g_app_info_get_default_for_type("text/html", false)); }
    if (kind == "mail") return own(g_app_info_get_default_for_uri_scheme("mailto"));
    return db().get("org.cheetah.Terminal.desktop");
}

Strs initial_dock()
{
    Strs out;
    for (auto *n : { "Finder", "Launchpad", "Sherlock", "Player", "TextEdit", "Preview", "Calculator" }) out.push_back(fmt("org.cheetah.%s.desktop", n));
    if (db().get("libreoffice-writer.desktop")) out.push_back("libreoffice-writer.desktop");
    out.push_back("org.cheetah.Terminal.desktop"); out.push_back("org.cheetah.Preferences.desktop");
    return out;
}
}
