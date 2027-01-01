/* Icon themes that are here: reading them, giving them the names Cheetah uses, the web browser's compass.  See iconthemes.h. */
#include "iconthemes.h"

#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace iconthemes {
static const Str PREFIX = "github.";
static const std::pair<const char *, const char *> FOLDERS[] = { { "actions", "Actions" }, { "apps", "Applications" }, { "categories", "Categories" }, { "devices", "Devices" }, { "emblems", "Emblems" }, { "mimetypes", "MimeTypes" }, { "places", "Places" }, { "status", "Status" } };

/* Cheetah's own icon names, and the usual names under which a theme may have something fitting.
 * Where it has nothing, Cheetah's own drawing stays. */
Vec<std::pair<Str, Str>> ALIASES = {
    { "cheetah", "distributor-logo start-here" },
    { "cheetah-logo", "distributor-logo start-here" },
    { "cheetah-about", "computer" },
    { "cheetah-finder", "system-file-manager file-manager org.gnome.Nautilus" },
    { "cheetah-preferences", "preferences-system preferences-desktop gnome-control-center" },
    { "cheetah-calculator", "accessories-calculator gnome-calculator org.gnome.Calculator" },
    { "cheetah-textedit", "accessories-text-editor text-editor org.gnome.TextEditor" },
    { "cheetah-keycaps", "accessories-character-map gucharmap gnome-character-map" },
    { "cheetah-grab", "applets-screenshooter gnome-screenshot org.gnome.Screenshot" },
    { "cheetah-calendar", "office-calendar calendar x-office-calendar org.gnome.Calendar" },
    { "cheetah-dictionary", "accessories-dictionary gnome-dictionary" },
    { "cheetah-terminal", "utilities-terminal terminal org.gnome.Terminal" },
    { "cheetah-process-viewer", "utilities-system-monitor org.gnome.SystemMonitor" },
    { "cheetah-disk-usage", "org.gnome.baobab baobab disk-usage-analyzer filelight drive-harddisk" },
    { "cheetah-help-viewer", "help-browser system-help" },
    { "cheetah-sherlock", "sherlock catfish system-search" },
    { "cheetah-stickies", "sticky-notes tomboy gnome-sticky-notes-applet" },
    { "cheetah-clock", "clock gnome-clocks org.gnome.clocks preferences-system-time" },
    { "cheetah-expander", "file-roller ark org.gnome.FileRoller" },
    { "cheetah-preview", "image-viewer eog org.gnome.eog" },
    { "cheetah-player", "multimedia-video-player quicktime media-player totem org.gnome.Totem multimedia-player" },
    { "cheetah-photos", "multimedia-photo-manager shotwell org.gnome.Photos photos f-spot photobook" },
    { "cheetah-camera", "cheese org.gnome.Cheese camera-photo" },
    { "cheetah-weather", "weather org.gnome.Weather weather-few-clouds" },
    { "cheetah-characters", "org.gnome.Characters accessories-character-map gucharmap" },
    { "cheetah-force-quit", "gnome-panel-force-quit" },
    { "cheetah-compass", "safari com.apple.Safari apple-safari" },
    { "cheetah-launchpad", "launchpad launcher-program view-app-grid" },
    { "pref-general", "preferences-system preferences-desktop" },
    { "pref-access", "preferences-desktop-accessibility" },
    { "pref-accounts", "system-users" },
    { "pref-bluetooth", "preferences-system-bluetooth bluetooth blueman" },
    { "pref-datetime", "preferences-system-time date clock" },
    { "pref-defaults", "preferences-desktop-default-applications" },
    { "pref-desktop", "preferences-desktop-wallpaper" },
    { "pref-displays", "preferences-desktop-display video-display" },
    { "pref-dock", "dock avant-window-navigator plank" },
    { "pref-energy", "preferences-system-power energy gnome-power-manager" },
    { "pref-international", "preferences-desktop-locale" },
    { "pref-keyboard", "preferences-desktop-keyboard input-keyboard" },
    { "pref-login", "login-photo preferences-desktop-user" },
    { "pref-menubar", "gnome-panel panel" },
    { "pref-mouse", "preferences-desktop-mouse mouse input-mouse" },
    { "pref-network", "preferences-system-network network-workgroup" },
    { "pref-notifications", "preferences-system-notifications gnome-panel-notification-area" },
    { "pref-printers", "printer" },
    { "pref-screensaver", "preferences-desktop-screensaver" },
    { "pref-sharing", "preferences-system-sharing folder-remote" },
    { "pref-shortcuts", "preferences-desktop-keyboard-shortcuts" },
    { "pref-software", "system-software-update system-software-install" },
    { "pref-sound", "preferences-desktop-sound multimedia-volume-control audio-card" },
    { "pref-windows", "preferences-system-windows" },
    { "dialog-warning-aqua", "dialog-warning" },
    { "edit-delete-aqua", "user-trash edit-clear" },
    { "changes-prevent-aqua", "dialog-password" },
    // the programs Debian adds
    { "org.gnome.Logs", "gnome-logs logviewer utilities-log-viewer" },
    { "org.gnome.DiskUtility", "gnome-disks gnome-disk-utility palimpsest" },
    { "org.gnome.Nettool", "gnome-nettool" },
    { "org.gnome.SimpleScan", "simple-scan scanner camera" },
    { "org.gnome.Chess", "gnome-chess gnome_chess" },
    { "org.gnome.Contacts", "gnome-contacts contacts x-office-address-book" },
    { "org.gnome.baobab", "baobab" },
    { "org.gnome.font-viewer", "gnome-font-viewer fonts" },
    { "hardinfo2", "hardinfo hwinfo" },
    { "system-config-printer", "printer" },
    { "internet-web-browser", "web-browser" },
    { "internet-mail", "emblem-mail email" },
    { "libreoffice-main", "libreoffice-startcenter openofficeorg ooo-writer" },
    { "libreoffice-startcenter", "openofficeorg ooo-writer" },
    { "libreoffice-writer", "ooo-writer" },
    { "libreoffice-calc", "ooo-calc" },
    { "libreoffice-impress", "ooo-impress" },
    { "libreoffice-draw", "ooo-draw" },
    { "libreoffice-math", "ooo-math" },
    { "libreoffice-base", "ooo-base openofficeorg3-base" },
    { "folder-applications", "folder2 folder" },
    { "folder-utilities", "folder4 folder" },
    { "folder-favorites", "user-bookmarks folder-bookmarks folder" },
    { "folder-drag-accept", "folder-open" },
    { "folder-home", "user-home" },
    { "drive-harddisk-system", "drive-harddisk" },
    { "media-removable", "drive-removable-media" },
    { "multimedia-audio-player", "audio-player music totem" },
    { "multimedia-video-player", "video-player totem" },
    { "multimedia-photo-viewer", "image-viewer eog" },
    { "preferences-system-power", "gnome-power-manager energy" },
    { "dialog-question", "gtk-dialog-question" },
    { "dialog-error", "gtk-dialog-error error" },
    { "process-stop", "stock_stop gtk-stop" },
    { "system-search", "search" },
    { "application-gzip", "application-x-gzip package-x-generic" },
    { "application-x-xz-compressed-tar", "application-x-compressed-tar package-x-generic" },
    { "application-vnd.debian.binary-package", "application-x-deb package-x-generic" },
    { "application-json", "application-javascript text-x-script application-x-javascript text-x-generic" },
    { "thunderbird-generic", "thunderbird internet-mail emblem-mail email" },
    { "audio-card", "gnome-sound-properties sound multimedia-volume-control" },
    { "drive-multidisk", "drive-harddisk" },
    { "application-x-generic", "unknown application-octet-stream" },
    { "zoom-in", "gtk-zoom-in stock_zoom-in" },
    { "zoom-out", "gtk-zoom-out stock_zoom-out" },
    { "zoom-original", "gtk-zoom-100 stock_zoom-1" },
    { "list-add", "gtk-add stock_add" },
    { "media-playback-start", "gtk-media-play-ltr stock_media-play player_play" },
    { "media-playback-pause", "gtk-media-pause stock_media-pause player_pause" },
    { "media-playback-stop", "gtk-media-stop stock_media-stop player_stop" },
    { "media-skip-forward", "gtk-media-next-ltr stock_media-next player_end" },
    { "media-skip-backward", "gtk-media-previous-ltr stock_media-prev player_start" },
    { "text-xml", "application-xml text-html" },
    { "text-csv", "x-office-spreadsheet" },
    { "text-markdown", "text-x-readme text-x-generic" },
    { "text-rtf", "application-rtf x-office-document" },
};
static Str alias(const Str &name) { for (auto &a : ALIASES) if (a.first == name) return a.second; return ""; }

std::optional<std::pair<Str, Str>> homes_hook;
std::function<Names()> own_names_hook;
std::function<Strs()> browser_icon_hook;

/* ---- small things ---- */
/* str.isprintable() */
static bool printable(gunichar c)
{
    if (c == ' ') return true;
    switch (g_unichar_type(c)) {
    case G_UNICODE_CONTROL: case G_UNICODE_FORMAT: case G_UNICODE_SURROGATE: case G_UNICODE_PRIVATE_USE: case G_UNICODE_UNASSIGNED:
    case G_UNICODE_LINE_SEPARATOR: case G_UNICODE_PARAGRAPH_SEPARATOR: case G_UNICODE_SPACE_SEPARATOR: return false;
    default: return true;
    }
}

bool safe(View part)
{
    if (part.empty() || part == "." || part == ".." || part.size() > 200) return false;
    if (part.find_first_of("/\\,") != View::npos || !g_utf8_validate_len(part.data(), part.size(), nullptr)) return false;
    for (auto c : chars(part)) if (!printable(c)) return false;
    return true;
}

static bool all_safe(const Str &path) { for (auto &p : split(path, "/")) if (!safe(p)) return false; return true; }

/* os.listdir(), which complains */
static Strs listed(const Str &p)
{
    DIR *d = opendir(p.c_str());
    if (!d) os_error(errno);
    Strs out;
    while (dirent *e = readdir(d)) if (Str n = e->d_name; n != "." && n != "..") out.push_back(n);
    closedir(d);
    return out;
}
static Strs sorted(Strs v) { std::sort(v.begin(), v.end()); return v; }
static Str link_of(const Str &p) { char b[4096]; ssize_t n = readlink(p.c_str(), b, sizeof b); if (n < 0) os_error(errno); return Str(b, n); }
static void drop(const Str &p) { if (::unlink(p.c_str())) os_error(errno); }
static void link_to(const Str &target, const Str &p) { if (symlink(target.c_str(), p.c_str())) os_error(errno); }

void walk(const Str &top, const std::function<void(const Str &, Strs &, const Strs &)> &fn, bool from_below)
{
    DIR *d = opendir(top.c_str());
    if (!d) return;
    Strs dirs, files;
    while (dirent *e = readdir(d)) if (Str n = e->d_name; n != "." && n != "..") (is_dir(path_join(top, n)) ? dirs : files).push_back(n);
    closedir(d);
    if (!from_below) fn(top, dirs, files);
    for (auto &n : Strs(dirs)) if (Str p = path_join(top, n); !is_link(p)) walk(p, fn, from_below);
    if (from_below) fn(top, dirs, files);
}

void wipe(const Str &folder) { if (is_dir(folder) && !is_link(folder)) remove_tree(folder); }

/* ---- an index.theme ---- */
Str Folder::text(View key) const { for (auto &x : v) if (x.first == key) return x.second; return ""; }
int64_t Folder::number(View key, int64_t otherwise) const { return to_int(text(key)).value_or(otherwise); }
void Folder::set(View key, const Str &value)
{
    for (auto &x : v) if (x.first == key) { x.second = value; return; }
    v.emplace_back(Str(key), value);
}

/* None if it is not an icon theme */
std::optional<Index> read_index(const Str &path)
{
    static const Re context("[A-Za-z ]{1,40}"), small("[0-9]{1,4}"), plain("[^\\[\\]]+"), square("([1-9][0-9]{1,2})x\\1/([a-z]+)");
    std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> k(g_key_file_new(), g_key_file_unref);
    try {
        Str t = swap_all(swap_all(valid(read_file(path)), "\r\n", "\n"), "\r", "\n");
        if (!g_key_file_load_from_data(k.get(), t.data(), t.size(), G_KEY_FILE_NONE, nullptr)) return {};
    } catch (const Trouble &) { return {}; }
    auto get = [&](const Str &group, const char *key) { return strip(take(g_key_file_get_string(k.get(), group.c_str(), key, nullptr))); };
    auto number = [&](const Str &group, const char *key) -> int64_t { Str v = get(group, key); return small.full(v) ? *to_int(v) : 0; };
    if (get("Icon Theme", "Directories").empty()) return {};
    Str top = dir_name(path);
    Index out;
    std::set<Str> seen;
    for (auto &x : split(get("Icon Theme", "Directories") + "," + get("Icon Theme", "ScaledDirectories"), ",")) {
        Str d = rstrip(strip(x), "/");
        int64_t size = d.empty() ? 0 : number(d, "Size");
        if (seen.count(d) || !size || !all_safe(d) || !plain.full(d) || !is_dir(path_join(top, d))) continue;
        seen.insert(d);
        Folder f{ d, {} };
        Str type = get(d, "Type");
        f.set("Size", fmt("%d", size)); f.set("Type", type == "Fixed" || type == "Scalable" || type == "Threshold" ? type : "Threshold");
        for (auto *key : { "MinSize", "MaxSize", "Threshold", "Scale" }) if (int64_t n = number(d, key)) f.set(key, fmt("%d", n));
        if (Str c = get(d, "Context"); context.full(c)) f.set("Context", c);
        out.dirs.push_back(f);
    }
    Strs forgotten;                                                     // folders of a plain size
    for (auto &a : list_dir(top)) if (a[0] != '.' && is_dir(path_join(top, a))) for (auto &b : list_dir(path_join(top, a))) if (b[0] != '.') forgotten.push_back(a + "/" + b);
    for (auto &d : sorted(forgotten)) {
        Match m = square.full(d);
        if (!m || seen.count(d) || !is_dir(path_join(top, d))) continue;
        for (auto &f : FOLDERS) if (m[2] == f.first) out.dirs.push_back({ d, { { "Size", m[1] }, { "Type", "Fixed" }, { "Context", f.second } } });
    }
    Vec<gunichar> name;
    for (auto c : chars(get("Icon Theme", "Name"))) if (printable(c)) name.push_back(c);
    out.name = strip(cut(utf8(name), 0, 60));
    for (auto &x : split(get("Icon Theme", "Inherits"), ",")) if (Str s = strip(x); !s.empty()) out.inherits.push_back(s);
    if (out.dirs.empty()) return {};
    return out;
}

int64_t width(const Str &path)
{
    char b[24];
    int f = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (f < 0) os_error(errno);
    ssize_t n = ::read(f, b, sizeof b);
    close(f);
    if (n < (ssize_t)sizeof b) throw std::runtime_error("unpack requires a buffer of 4 bytes");
    return (int64_t)(uint8_t)b[16] << 24 | (int64_t)(uint8_t)b[17] << 16 | (int64_t)(uint8_t)b[18] << 8 | (uint8_t)b[19];
}

Drawings drawings(const Str &top, const Vec<Folder> &dirs)
{
    Drawings out;
    for (auto &f : dirs) for (auto &n : sorted(listed(path_join(top, f.dir)))) {
        auto [stem, ext] = split_ext(n);
        Str path = path_join(top, f.dir, n);
        if ((ext != ".png" && ext != ".svg") || !is_file(path)) continue;
        int64_t size = f.text("Type") != "Scalable" ? f.number("Size") : ext == ".svg" ? 128 : width(path);
        auto it = out.find(stem);
        if (it == out.end() || size > it->second.second) out[stem] = { path, size };
    }
    return out;
}

/* ---- the names Cheetah uses ---- */
static Str own_folder()
{
    Strs where;
    for (auto &d : { env("CHEETAH_DATA"), dir_name(real_path("/proc/self/exe")) + "/../data" }) if (!d.empty()) where.push_back(d);
    for (auto *const *d = g_get_system_data_dirs(); *d; d++) where.push_back(*d);
    for (auto &d : where) if (Str p = path_join(d, "icons", "Cheetah"); is_dir(p)) return real_path(p);
    return "";
}

Names own_names()
{
    if (own_names_hook) return own_names_hook();
    using Drawn = std::pair<Str, Str>;                                  // the kind and the name
    Vec<Vec<Drawn>> drawn;
    std::map<Str, size_t> at;                                           // of a drawing in drawn
    if (Str top = own_folder(); !top.empty()) walk(top, [&](const Str &d, Strs &, const Strs &files) {
        for (auto &f : files) {
            if (!f.ends_with(".svg")) continue;
            auto [it, fresh] = at.emplace(read_file(path_join(d, f)), drawn.size());
            if (fresh) drawn.emplace_back();
            drawn[it->second].emplace_back(base_name(d), f.substr(0, f.size() - 4));
        }
    });
    Names out;
    /* those of the same kind come first: a program before a kind of file that looks like it */
    for (auto &same : drawn) for (auto &[kind, n] : same) {
        auto order = same;
        std::sort(order.begin(), order.end(), [&, k = kind](const Drawn &a, const Drawn &b) { return std::pair(a.first != k, a) < std::pair(b.first != k, b); });
        Strs others;
        for (auto &x : order) if (x.second != n) others.push_back(x.second);
        out[n] = others;
    }
    return out;
}

/* Python's way of writing texts and lists, because the session compares these numbers with its own */
static Str repr(const Str &s) { return has(s, "'") && !has(s, "\"") ? "\"" + s + "\"" : "'" + swap_all(swap_all(s, "\\", "\\\\"), "'", "\\'") + "'"; }
Str stamp(const Names &own)
{
    std::map<Str, Str> aliases(ALIASES.begin(), ALIASES.end());
    Strs a, o;
    for (auto &[k, v] : aliases) a.push_back("(" + repr(k) + ", " + repr(v) + ")");
    for (auto &[k, v] : own) { Strs r; for (auto &x : v) r.push_back(repr(x)); o.push_back("(" + repr(k) + ", [" + join(", ", r) + "])"); }
    Str t = "([" + join(", ", a) + "], [" + join(", ", o) + "])";
    return take(g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)t.data(), t.size())).substr(0, 16);
}

/* Give the names Cheetah uses to the theme's fitting drawings. True if there were any.
 * A name without a drawing of its own shares that of a name which means the same to Cheetah. */
bool add_names(const Str &top, const Drawings &big, const Names &own, const std::map<Str, Str> &lost)
{
    std::map<Str, Str> lower;
    for (auto &x : big) lower.emplace(fold(x.first), x.first);
    Str folder = path_join(top, "cheetah-names");
    wipe(folder);
    std::set<Str> names;
    for (auto &x : ALIASES) names.insert(x.first);
    for (auto &x : own) names.insert(x.first);
    for (auto &x : lost) names.insert(x.first);
    for (auto &name : names) {
        if (big.count(name)) continue;
        Strs others = words_of(alias(name));
        if (auto it = lost.find(name); it != lost.end()) others.push_back(it->second);
        if (auto it = own.find(name); it != own.end()) for (auto &same : it->second) { others.push_back(same); for (auto &x : words_of(alias(same))) others.push_back(x); }
        const std::pair<Str, int64_t> *source = nullptr;
        for (auto &o : others) if (auto it = lower.find(fold(o)); it != lower.end() && big.at(it->second).second >= 32) { source = &big.at(it->second); break; }
        if (!source) continue;
        if (!make_dirs(folder)) os_error(errno);
        link_to(rel_path(real_path(source->first), real_path(folder)), path_join(folder, name + split_ext(source->first).second));
    }
    return is_dir(folder);
}

static const Folder NAMED{ "cheetah-names", { { "Size", "128" }, { "MinSize", "8" }, { "MaxSize", "512" }, { "Type", "Scalable" }, { "Context", "Applications" } } };
/* This one comes last: the theme may have a drawing of the browser's own, such as Firefox's, and of
 * folders that suit a size equally well GTK 3 takes the last. */
static const Folder BROWSER{ "cheetah-browser", NAMED.v };
static bool mac(const Str &s) { static const Re r("mac[ ._-]?os|os[ ._-]?x(?![a-z])|white-?sur", "i"); return (bool)r.search(s); }

/* The folders for index.theme, with those Cheetah adds. */
Vec<Folder> layout(const Str &ident, const Str &title, Vec<Folder> dirs, bool named)
{
    if (named) dirs.push_back(NAMED);
    if (mac(ident + " " + title)) dirs.push_back(BROWSER);
    return dirs;
}

static Strs browser_icon()
{
    if (browser_icon_hook) return browser_icon_hook();
    auto app = own(g_app_info_get_default_for_type("x-scheme-handler/https", false));
    GIcon *icon = app ? g_app_info_get_icon(app) : nullptr;
    Strs out;
    if (icon && G_IS_THEMED_ICON(icon)) for (auto *const *n = g_themed_icon_get_names(G_THEMED_ICON(icon)); n && *n; n++) out.push_back(*n);
    return out;
}

/* On a Mac the web is behind a compass, so in sets of Mac icons the default web browser gets the
 * theme's Safari icon, or else Cheetah's compass. It is done with links under the names of the
 * browser's icon, which every program finds. */
void browser()
{
    std::set<Str> names;
    for (auto &n : browser_icon()) if (safe(n) && !n.ends_with("-symbolic")) names.insert(n);
    Str icons = homes().second, own = own_folder();
    if (!is_dir(icons)) return;
    for (auto &ident : sorted(listed(icons))) {
        if (store_of(ident).empty()) continue;
        Str top = real_path(path_join(icons, ident)), folder = path_join(top, BROWSER.dir);
        auto found = read_index(path_join(top, "index.theme"));
        if (!found || !mac(ident + " " + found->name)) continue;
        std::erase_if(found->dirs, [](auto &f) { return f.dir == BROWSER.dir; });
        auto big = drawings(top, found->dirs);
        auto it = big.find("cheetah-compass");
        Str art = it != big.end() ? real_path(it->second.first) : own.empty() ? "" : path_join(own, "scalable", "apps", "cheetah-compass.svg");
        std::map<Str, Str> want, now;
        if (!art.empty() && is_file(art)) for (auto &n : names) want[n + split_ext(art).second] = art;
        try {
            if (is_dir(folder)) for (auto &f : listed(folder)) now[f] = link_of(path_join(folder, f));
            if (want == now) continue;
            /* made aside and put in place at once: every program of Cheetah may be doing this at the same time */
            Str fresh = path_join(top, ".browser-XXXXXX");
            if (!mkdtemp(fresh.data()) || chmod(fresh.c_str(), 0755)) os_error(errno);
            try {
                for (auto &[f, to] : want) link_to(to, path_join(fresh, f));
                wipe(folder);
                if (rename(fresh.c_str(), folder.c_str())) os_error(errno);
            } catch (const Trouble &) { wipe(fresh); throw; }
        } catch (const Trouble &) { continue; }                         // another one was faster, or it stays as it was
    }
}

void write_index(const Str &top, const Str &title, const Vec<Folder> &dirs, const Strs &inherits, const Str &names)
{
    Strs all;
    for (auto &f : dirs) all.push_back(f.dir);
    Str t = fmt("[Icon Theme]\nName=%s\nInherits=%s\nExample=folder\nX-Cheetah-Names=%s\nDirectories=%s\n", swap_all(title, "\\", "\\\\"), join(",", inherits), names, join(",", all));
    for (auto &f : dirs) { t += "\n[" + f.dir + "]\n"; for (auto &x : f.v) t += x.first + "=" + x.second + "\n"; }
    replace_file(path_join(top, "index.theme"), t);
}

/* Give the themes fetched earlier the names that a newer Cheetah uses, such as those of its new
 * programs. It works on what is there already, without the network. */
void refresh()
{
    Str icons = homes().second, now;
    std::optional<Names> own;
    for (auto &ident : is_dir(icons) ? sorted(listed(icons)) : Strs()) {
        if (store_of(ident).empty()) continue;
        Str top = real_path(path_join(icons, ident)), index = path_join(top, "index.theme");
        if (!own) { own = own_names(); now = stamp(*own); }
        try {
            if (has(read_file(index), "X-Cheetah-Names=" + now + "\n")) continue;
            auto found = read_index(index);
            if (!found) continue;
            std::erase_if(found->dirs, [](auto &f) { return f.dir == NAMED.dir || f.dir == BROWSER.dir; });
            auto big = drawings(top, found->dirs);
            Str folder = path_join(top, NAMED.dir);
            /* names of the theme's own that led to a drawing which was dropped; only these links still know where to */
            std::map<Str, Str> lost;
            if (is_dir(folder)) for (auto &f : listed(folder)) {
                Str stem = split_ext(f).first, to = split_ext(base_name(real_path(path_join(folder, f)))).first;
                if (std::none_of(ALIASES.begin(), ALIASES.end(), [&](auto &a) { return a.first == stem; }) && !own->count(stem) && big.count(to)) lost[stem] = to;
            }
            bool named = add_names(top, big, *own, lost);
            write_index(top, found->name, layout(ident, found->name, found->dirs, named), found->inherits, now);
        } catch (const Trouble &) { continue; }                         // it goes on as it was
    }
    browser();
}

/* ---- the stores ---- */
std::pair<Str, Str> homes()
{
    if (homes_hook) return *homes_hook;
    return { path_join(user_data(), "cheetah", "icon-themes"), path_join(user_data(), "icons") };
}

/* the links in the icons folder that lead into a store */
static Strs links_of(const Str &store)
{
    auto [stores, icons] = homes();
    Str base = path_join(stores, store);
    Strs out;
    if (!is_dir(icons)) return out;
    for (auto &f : listed(icons)) if (Str p = path_join(icons, f); f.starts_with(PREFIX) && is_link(p) && (link_of(p) + "/").starts_with(base + "/")) out.push_back(p);
    return out;
}

Strs installed(const Str &store) { Strs out; for (auto &p : links_of(store)) out.push_back(base_name(p)); return out; }
void unlink_store(const Str &store) { for (auto &p : links_of(store)) drop(p); }

Str store_of(const Str &ident)
{
    auto [stores, icons] = homes();
    Str p = path_join(icons, ident);
    if (!ident.starts_with(PREFIX) || !is_link(p)) return "";
    Str rel = split(rel_path(link_of(p), stores), "/")[0];
    return rel == "." || rel == ".." ? "" : rel;
}

void remove(const Str &ident)
{
    Str store = store_of(ident);
    if (store.empty()) return;
    unlink_store(store);
    wipe(path_join(homes().first, store));
}
}
