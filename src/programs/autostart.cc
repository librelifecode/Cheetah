/* Programs that open at login: see autostart.h. */
#include "autostart.h"

namespace autostart {
static const char *G = "Desktop Entry";
// Cheetah does these jobs itself; a second one would only get in the way
static const Strs ALREADY = { "polkit-mate-authentication-agent", "polkit-gnome-authentication-agent", "polkit-kde-authentication-agent", "lxpolkit", "lxqt-policykit-agent", "light-locker", "xscreensaver", "mate-screensaver", "cinnamon-screensaver", "xfce4-screensaver", "xfce4-notifyd", "notification-daemon", "dunst" };

Str user_dir() { return path_join(user_config(), "autostart"); }
Strs folders()
{
    Strs v = { user_dir() };
    for (auto *d = g_get_system_config_dirs(); *d; d++) v.push_back(path_join(*d, "autostart"));
    return v;
}

static std::optional<Entry> read(const Str &path)
{
    std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> k(g_key_file_new(), g_key_file_unref);
    if (!g_key_file_load_from_file(k.get(), path.c_str(), G_KEY_FILE_NONE, nullptr)) return std::nullopt;
    auto get = [&](const char *n, const char *d = "") { char *v = g_key_file_get_string(k.get(), G, n, nullptr); return v ? take(v) : Str(d); };
    auto list = [&](const char *n) { Strs v; for (auto &x : split(get(n), ";")) if (!x.empty()) v.push_back(x); return v; };
    Entry e;
    e.id = base_name(path);
    char *name = g_key_file_get_locale_string(k.get(), G, "Name", nullptr, nullptr);
    e.name = name ? take(name) : e.id;
    e.comment = take(g_key_file_get_locale_string(k.get(), G, "Comment", nullptr, nullptr));
    e.command = get("Exec");
    Str i = get("Icon");
    if (i.starts_with("/")) { auto f = own(g_file_new_for_path(i.c_str())); e.icon = own(g_file_icon_new(f)); }
    else {
        const char *names[] = { i.c_str(), "application-x-executable" };
        e.icon = own(g_themed_icon_new_from_names((char **)(i.empty() ? names + 1 : names), i.empty() ? 1 : 2));
    }
    e.hidden = lower(get("Hidden")) == "true" || lower(get("X-GNOME-Autostart-enabled")) == "false";
    Strs only = list("OnlyShowIn"), never = list("NotShowIn");
    Str t = get("TryExec");
    e.ours = (only.empty() || has(only, "Cheetah")) && !has(never, "Cheetah") && !e.command.empty() && get("Type", "Application") == "Application" && (t.empty() || !which(t).empty());
    e.on = e.ours && !e.hidden;
    return e;
}

Vec<Entry> entries()
{
    std::set<Str> seen;
    Vec<Entry> out;
    for (auto &d : folders()) {
        Strs names = list_dir(d);
        std::sort(names.begin(), names.end());
        for (auto &n : names) {
            if (!n.ends_with(".desktop") || seen.count(n)) continue;
            seen.insert(n);
            auto e = read(path_join(d, n));
            if (e && e->ours && std::none_of(ALREADY.begin(), ALREADY.end(), [&](auto &x) { return has(e->command, x); })) out.push_back(*e);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](auto &a, auto &b) { return fold(a.name) < fold(b.name); });
    return out;
}

void set(const Str &id, bool on)
{
    Str src;
    for (auto &d : folders()) if (exists(path_join(d, id))) { src = path_join(d, id); break; }
    if (src.empty()) return;
    std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> k(g_key_file_new(), g_key_file_unref);
    if (!g_key_file_load_from_file(k.get(), src.c_str(), (GKeyFileFlags)(G_KEY_FILE_KEEP_COMMENTS | G_KEY_FILE_KEEP_TRANSLATIONS), nullptr)) return;
    g_key_file_set_boolean(k.get(), G, "Hidden", !on);
    g_key_file_remove_key(k.get(), G, "X-GNOME-Autostart-enabled", nullptr);
    make_dirs(user_dir());
    g_key_file_save_to_file(k.get(), path_join(user_dir(), id).c_str(), nullptr);
}

void add(const Str &name, const Str &command, const Str &icon)
{
    make_dirs(user_dir());
    Str base;
    for (gunichar c : chars(name)) base += g_unichar_isalnum(c) ? utf8(c) : "-";
    base = lower(strip(base, "-"));
    if (base.empty()) base = "item";
    Str p = path_join(user_dir(), base + ".desktop");
    for (int n = 2; exists(p); n++) p = path_join(user_dir(), fmt("%s-%d.desktop", base, n));
    std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> k(g_key_file_new(), g_key_file_unref);
    for (auto &[a, b] : { std::pair<const char *, Str>{ "Type", "Application" }, { "Name", name }, { "Exec", command }, { "Icon", icon } })
        if (!b.empty()) g_key_file_set_string(k.get(), G, a, b.c_str());
    g_key_file_save_to_file(k.get(), p.c_str(), nullptr);
}
}
