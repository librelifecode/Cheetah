/* Films on web pages: see webvideo.h. */
#include "webvideo.h"

#include <unistd.h>

namespace webvideo {
static const char *MARK = "ytdl://";
static const Strs SITES{ "youtube.com", "youtu.be", "youtube-nocookie.com", "vimeo.com", "dailymotion.com", "dai.ly", "twitch.tv", "soundcloud.com", "bilibili.com", "tiktok.com" };
/* First what comes in short pieces (HLS), picture and sound apart or together, then whole files. YouTube also has files
 * in the "dash" container, and GStreamer cannot jump in those: they get stuck. So they are taken only if there is nothing else. */
#define WHOLE "[protocol~='^https?$'][container!$=?_dash]"
static const char *FORMAT = "bv*[protocol^=m3u8]+ba[protocol^=m3u8]/b[protocol^=m3u8]/bv*" WHOLE "+ba" WHOLE "/b" WHOLE "/bv*+ba/b/ba";
static const char *ORDER = "res:1080,vcodec:h264,acodec:aac";           // sharp enough for most screens, and light to show
static const Strs RUNTIMES{ "--js-runtimes", "node", "--js-runtimes", "quickjs" };     // YouTube needs one; without these yt-dlp looks for deno only
constexpr int MOST = 200;                                               // of a list

/* The parts of an address, taken apart as urllib.parse.urlsplit() does it; nothing if it minds the address. */
struct Url { Str scheme, host, path; };
static std::optional<Url> take_apart(View address)
{
    size_t from = 0;
    while (from < address.size() && (unsigned char)address[from] <= ' ') from++;
    Str s(address.substr(from));
    std::erase_if(s, [](char c) { return c == '\t' || c == '\r' || c == '\n'; });
    Url u;
    size_t i = s.find(':');
    if (i != Str::npos && i > 0 && g_ascii_isalpha(s[0]) && std::all_of(s.begin(), s.begin() + i, [](char c) { return g_ascii_isalnum(c) || c == '+' || c == '-' || c == '.'; })) { u.scheme = lower(s.substr(0, i)); s.erase(0, i + 1); }
    Str net;
    if (s.starts_with("//")) {
        size_t e = std::min(s.find_first_of("/?#", 2), s.size());
        net = s.substr(2, e - 2); s.erase(0, e);
        if (has(net, "[") != has(net, "]")) return {};
        if (has(net, "[")) {
            auto [before, open, rest] = partition(rpartition(net, "@").b, "[");
            Str name = partition(rest, "]").a, port = partition(rest, "]").b;
            if (open.empty()) name = partition(before, ":").a; else if (!before.empty() || (!port.empty() && port[0] != ':')) return {};
            static const Re future("v[a-fA-F0-9]+\\..+");
            if (name.starts_with("v")) { if (!future.full(name)) return {}; }
            else {
                auto [ip, percent, zone] = partition(name, "%");
                if ((!percent.empty() && (zone.empty() || has(zone, "%")))) return {};
                auto a = own(g_inet_address_new_from_string(ip.c_str()));
                if (!a || g_inet_address_get_family(a) != G_SOCKET_FAMILY_IPV6) return {};
            }
        }
        /* letters such as ℀ that stand for “a/c” */
        Str n = net;
        std::erase_if(n, [](char c) { return strchr("@:#?", c) && c; });
        Str whole = take(g_utf8_normalize(n.c_str(), -1, G_NORMALIZE_ALL_COMPOSE));
        if (n != whole && whole.find_first_of("/?#@:") != Str::npos) return {};
    }
    u.path = s.substr(0, s.find_first_of("?#"));
    Str at = rpartition(net, "@").b;
    auto [before, open, rest] = partition(at, "[");
    Str host = open.empty() ? partition(at, ":").a : partition(rest, "]").a;
    auto [name, percent, zone] = partition(host, "%");
    u.host = lower(name) + percent + zone;
    return u;
}
static bool is_http(const Url &u) { return u.scheme == "http" || u.scheme == "https"; }

bool is_page(View uri) { return uri.starts_with(MARK); }
Str plain(View uri) { return Str(is_page(uri) ? uri.substr(strlen(MARK)) : uri); }

Str page(const Str &address)
{
    static const Re gap("\\s");
    Str a = plain(strip(address));
    if (!has(a, "://")) a = "https://" + a;
    auto u = take_apart(a);
    return u && is_http(*u) && has(u->host, ".") && !gap.search(a) ? MARK + a : "";
}

bool known(const Str &address)
{
    auto u = take_apart(address);
    if (!u || !is_http(*u)) return false;
    Str p = lower(u->path);
    if (media::ends_with(p, media::AUDIO) || media::ends_with(p, media::VIDEO)) return false;
    for (auto &s : SITES) if (u->host == s || u->host.ends_with("." + s)) return true;
    return false;
}

Str name_of(const Str &uri)
{
    static const Re start("^https?://(www\\.)?");
    if (is_page(uri)) return start.sub(plain(uri), "");
    auto u = take_apart(uri);
    if (!u) return uri;
    Str n = split_ext(base_name(rstrip(unquote(is_http(*u) ? u->path : uri), "/"))).first;
    return n.empty() ? uri : n;
}

/* One that people installed for themselves goes first: Debian's is often too old, and the desktop's own PATH may leave theirs out. */
Str tool()
{
    Str own_ = expand_home("~/.local/bin/yt-dlp");
    return is_file(own_) && !access(own_.c_str(), X_OK) ? own_ : which("yt-dlp");
}

Found read(const Str &text, const Str &asked)
{
    static const Re http("https?://");
    Json d = Json::parse(text);
    auto nothing = [] { throw Trouble("nothing"); };
    if (!d.is(Json::DICT)) nothing();
    auto first = [](const Json &d, std::initializer_list<const char *> keys) { for (auto *k : keys) if (d[k].truth()) return d[k].text(); return Str(); };
    Found f;
    f.title = first(d, { "title" }); f.artist = first(d, { "artist", "uploader", "channel" }); f.seconds = d["duration"].real();
    if (Str kind = d["_type"].text(); kind == "playlist" || kind == "multi_video") {
        for (auto &e : d["entries"].list) {
            if (!e.truth()) continue;
            if (!e.is(Json::DICT)) nothing();
            Str p = page(first(e, { "webpage_url", "url" }));
            if (p.empty() || p == asked) continue;
            Str title = first(e, { "title" });
            f.entries.push_back({ p, title.empty() ? name_of(p) : title, e["duration"].real() });
        }
    } else {
        auto &two = d["requested_formats"];
        for (auto &p : two.truth() ? two.list : Vec<Json>{ d }) {
            if (!p.is(Json::DICT)) nothing();
            if (!http.match(p["url"].text())) continue;
            media::Headers h;
            for (auto &[k, v] : p["http_headers"].dict) h.emplace_back(k, v.is(Json::TEXT) ? v.s : v.dump());
            if (f.parts.size() < 2) f.parts.push_back({ p["url"].text(), h });
        }
    }
    if (f.parts.empty() && f.entries.empty()) nothing();
    return f;
}

Str reason(const Str &err)
{
    static const Re colour("\\x1b\\[[\\d;]*m"), site("^\\[[^\\]]*\\]\\s*(\\S+:\\s)?"), advice("; please report|\\s*Use --|\\s*See  ?http|\\. Confirm you are on the latest");
    Str last;
    bool any = false;
    for (auto &l : lines_of(err)) if (l.starts_with("ERROR:")) { last = l.substr(6); any = true; }
    if (!any) return "";
    Str t = site.sub(strip(colour.sub(last, "")), "");
    return cut(strip(advice.split(t)[0]), 0, 300);
}

Lookup::Lookup(const Str &u, Done d) : uri(u), program(tool()), done(std::move(d)) {}

void Lookup::begin()
{
    if (!program.empty()) ask(RUNTIMES);
    else idle([me = Keep<Lookup>(this)] { me->tell({}, "The program yt-dlp finds the videos on web pages, and it is not installed. Install the package yt-dlp and try again."); });
}

void Lookup::ask(const Strs &more)
{
    Strs a{ program, "--dump-single-json", "--flat-playlist", "--no-playlist", "--playlist-items", fmt("1:%d", MOST), "--no-warnings", "--socket-timeout", "20" };
    a.insert(a.end(), more.begin(), more.end());
    for (auto &x : Strs{ "-f", FORMAT, "-S", ORDER, "--", plain(uri) }) a.push_back(x);
    job = run_async(a, [me = Keep<Lookup>(this)](int code, Str out, Str err) { me->answered(code, out, err); });
}

void Lookup::answered(int code, const Str &out, const Str &err)
{
    if (!done) return;
    if (code && has(err, "no such option")) { ask({}); return; }       // a yt-dlp from before it needed them
    Found f;
    try { f = read(out, uri); }
    catch (const Trouble &) {
        Str why = reason(err);
        if (why.empty()) why = "yt-dlp found no video or music on this page.";
        tell({}, rstrip(why, ".") + ".\n\nSites change often. If this goes on, a newer yt-dlp may help: see Cheetah Help."); return;
    }
    tell(f, "");
}

void Lookup::tell(const Found &f, const Str &why) { if (Done d = std::exchange(done, nullptr)) d(f, why); }
void Lookup::stop() { done = nullptr; if (job) g_subprocess_force_exit(job); }
}
