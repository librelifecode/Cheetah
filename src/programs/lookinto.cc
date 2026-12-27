/* See quicklook.h.  As the functions at the top of cheetah/finder/quicklook.py. */
#include "quicklook.h"

#include "media.h"
#include "ops.h"
#include "packed.h"
#include "pictures.h"

#include <fcntl.h>
#include <unistd.h>

namespace finder {
static const Strs OFFICE = { "application/vnd.oasis.opendocument.", "application/vnd.openxmlformats-officedocument.", "application/msword", "application/vnd.ms-excel", "application/vnd.ms-powerpoint", "application/rtf", "text/rtf" };
static const Strs TEXTS = { "application/json", "application/xml", "application/javascript", "application/x-shellscript", "application/x-yaml", "application/yaml", "application/toml", "application/sql", "application/x-desktop", "application/x-perl", "application/x-ruby", "application/x-php" };
constexpr int TEXT_LIMIT = 400000;

Str local_path(const model::Item *i)
{
    if (!i->path.empty() || !i->info) return i->path;
    return take(g_file_get_path(model::file_for(i->target())));
}

static bool is_text(const Str &path)                        // Whether a file of no known kind can be read as text.
{
    char b[4096];
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = 0, k;
    while (n < (ssize_t)sizeof b && (k = read(fd, b + n, sizeof b - n)) > 0) n += k;
    close(fd);
    if (n <= 0 || memchr(b, 0, n)) return false;
    const char *end;
    return g_utf8_validate(b, n, &end) || end - b > n - 4;  // only the last letter is cut in half
}

Str kind_of(const model::Item *i)
{
    if (i->app || i->volume || i->mount) return "other";
    if (i->is_dir) return "folder";
    Str p = local_path(i), c = i->ctype, low = lower(p);
    auto starts = [&](const Strs &v) { return std::any_of(v.begin(), v.end(), [&](auto &x) { return c.starts_with(x); }); };
    auto plain = [&] { return (bool)g_content_type_is_a(c.c_str(), "text/plain"); };
    if (p.empty() || i->broken) return "other";
    if (c == "application/pdf") return "pdf";
    if (pictures::readable_types().count(c) || c.starts_with("image/svg")) return "picture";
    if ((starts({ "audio/", "video/" }) && !media::ends_with(low, media::LISTS)) || ((media::ends_with(low, media::AUDIO) || media::ends_with(low, media::VIDEO)) && !plain())) return "media";
    if (ops::is_archive(c)) return "archive";
    if (starts(OFFICE)) return "office";
    if (plain() || has(TEXTS, c) || ((c.empty() || c == "application/octet-stream") && is_text(p))) return "text";
    return "other";
}

static bool slide(const Str &n)
{
    if (!n.starts_with("ppt/slides/slide") || !n.ends_with(".xml") || n.size() < 21) return false;
    return all_digits(n.substr(16, n.size() - 20));
}

static Str unescaped(View s)                                // html.unescape(), for what is in XML
{
    static const std::map<Str, const char *> NAMES = { { "amp", "&" }, { "lt", "<" }, { "gt", ">" }, { "quot", "\"" }, { "apos", "'" }, { "nbsp", "\u00a0" } };
    Str out;
    for (size_t n = 0; n < s.size(); n++) {
        size_t e = s[n] == '&' ? s.substr(n, 12).find(';') : View::npos;
        if (e != View::npos) {
            Str name(s.substr(n + 1, e - 1));
            if (auto k = NAMES.find(name); k != NAMES.end()) { out += k->second; n += e; continue; }
            if (name.size() > 1 && name[0] == '#') {
                bool hex = name[1] == 'x' || name[1] == 'X';
                char *end;
                const char *from = name.c_str() + (hex ? 2 : 1);
                unsigned long v = g_ascii_isxdigit(*from) ? strtoul(from, &end, hex ? 16 : 10) : ~0ul;
                if (g_ascii_isxdigit(*from) && !*end) { out += v && v < 0x110000 && !(v >= 0xd800 && v < 0xe000) ? utf8((gunichar)v) : Str("\ufffd"); n += e; continue; }
            }
        }
        out += s[n];
    }
    return out;
}

Str office_text(const Str &path)
{
    Str xml;
    try {
        archives::Zip z(path);
        Vec<std::pair<int64_t, Str>> names;
        int64_t all = 0;
        for (auto &m : z.list) if (m.name == "content.xml" || m.name == "word/document.xml" || slide(m.name)) names.push_back({ slide(m.name) ? to_int(m.name.substr(16, m.name.size() - 20)).value_or(0) : -1, m.name });
        std::stable_sort(names.begin(), names.end(), [](auto &a, auto &b) { return a.first < b.first; });
        for (auto &n : names) all += z.find(n.second)->size;
        if (all > 60 << 20) return "";
        for (size_t n = 0; n < names.size(); n++) xml += (n ? "\n" : "") + valid(z.read(*z.find(names[n].second)));
    } catch (const std::exception &) { return ""; }
    for (auto *tag : { "automatic-styles", "font-face-decls", "scripts" }) {
        Str from = Str("<office:") + tag, to = Str("</office:") + tag + ">", kept;
        size_t at = 0, a = 0;
        while ((a = xml.find(from, a)) != Str::npos) {
            char next = a + from.size() < xml.size() ? xml[a + from.size()] : ' ';
            size_t b = xml.find(to, a);
            if (g_ascii_isalnum(next) || next == '_') { a++; continue; }
            if (b == Str::npos) break;
            kept.append(xml, at, a - at);
            at = a = b + to.size();
        }
        xml = kept.append(xml, at);
    }
    Str bare;
    for (size_t n = 0; n < xml.size(); n++) {
        if (xml[n] != '<') { bare += xml[n]; continue; }
        size_t e = xml.find('>', n + 1);
        if (e == Str::npos) { bare.append(xml, n); break; }
        View tag = View(xml).substr(n + 1, e - n - 1);
        if (tag == "/text:p" || tag == "/text:h" || tag == "/w:p" || tag == "/a:p" || tag == "text:line-break/" || tag == "w:br/") bare += '\n';
        else if (tag == "text:tab/" || tag == "w:tab/" || tag == "/table:table-cell") bare += '\t';
        else if (tag.empty()) { bare += '<'; continue; }
        n = e;
    }
    Str text = unescaped(bare), out;
    int lines = 0;
    for (char c : text) { lines = c == '\n' ? lines + 1 : 0; if (lines < 3) out += c; }
    return cut(strip(out), 0, TEXT_LIMIT);
}

std::pair<int, int> fitted(std::pair<double, double> size, std::pair<double, double> room, std::pair<int, int> smallest)
{
    double k = std::min({ 1., room.first / size.first, room.second / size.second });
    return { std::max(smallest.first, (int)nearest(size.first * k)), std::max(smallest.second, (int)nearest(size.second * k)) };
}
}
