#include "caldav.h"

#include <libsoup/soup.h>
#include <libxml/parser.h>

namespace caldav {
#define D "{DAV:}"
#define C "{urn:ietf:params:xml:ns:caldav}"
#define CS "{http://calendarserver.org/ns/}"
#define A "{http://apple.com/ns/ical/}"
#define NS "xmlns:d=\"DAV:\" xmlns:c=\"urn:ietf:params:xml:ns:caldav\" xmlns:cs=\"http://calendarserver.org/ns/\" xmlns:a=\"http://apple.com/ns/ical/\""
static const size_t MOST = 64 << 20;                        // bytes in one answer

Url split_url(const Str &url)
{
    static Re PARTS("^(?:([A-Za-z][A-Za-z0-9+.-]*):)?(?://([^/?#]*))?([^?#]*)(?:\\?([^#]*))?");
    static Re HOST("^(?:\\[([^\\]]*)\\]|([^:]*))(?::([0-9]*))?$");
    Match m = PARTS.match(url);
    Url u{ lower(m[1]), m[2], "", m[3], m[4] };
    Str at = rpartition(u.netloc, "@").b;
    Match h = HOST.match(at);
    if (h) { u.host = lower(h.took(1) ? h[1] : h[2]); u.port = (int)to_int(h[3]).value_or(0); }
    return u;
}

static Str join_url(const Str &base, const Str &to)
{
    char *s = g_uri_resolve_relative(base.c_str(), to.c_str(), G_URI_FLAGS_ENCODED, nullptr);
    return s ? take(s) : to;
}

Str tidy(const Str &given)
{
    static Re DAV_("^(webcal|caldav)(s?)://", "i"), WEB("^https?://", "i");
    Str url = DAV_.sub(strip(given), "https://");
    if (!WEB.match(url)) url = "https://" + url;
    Url p = split_url(url);
    if (p.host.empty() || p.host.find_first_of(" \t\n") != Str::npos) throw Failure("That is not the address of a server.");
    Str path = quote(unquote(p.path), "/:@!$&'()*+,;=~-._");
    return p.scheme + "://" + rpartition(p.netloc, "@").b + (path.empty() ? "/" : path) + (p.query.empty() ? "" : "?" + p.query);
}

bool is_local(const Str &host) { return host == "localhost" || host == "127.0.0.1" || host == "::1"; }

static Str kin(const Str &host)
{
    static Re NUMBER("^([0-9.]+|.*:.*)$"), SECOND_("\\.(co|com|org|net|ac|gov|edu)\\.[a-z]{2}$");
    if (NUMBER.match(host)) return host;
    Strs p = split(host, ".");
    size_t n = std::min(p.size(), (size_t)(SECOND_.search(host) ? 3 : 2));
    return join(".", Strs(p.end() - n, p.end()));
}

Client::Client(const Str &url, const Str &u, const Str &p, double timeout) : base(tidy(url)), user(u), password(p)
{
    session = soup_session_new_with_options("timeout", (guint)timeout, "proxy-resolver", nullptr, nullptr);
    soup_session_remove_feature_by_type(session, SOUP_TYPE_AUTH_MANAGER);
}

Client::~Client() { g_object_unref(session); }

bool Client::trusted(const Str &url) const                  // whether the password may go there
{
    Url a = split_url(base), b = split_url(url);
    if (a.scheme == b.scheme && a.netloc == b.netloc) return true;
    return b.scheme == "https" && (a.host == b.host || (a.scheme == "https" && kin(a.host) == kin(b.host)));
}

Client::Reply Client::once(const Str &method, const Str &url, const Str *body, const std::map<Str, Str> &headers)
{
    Str host = split_url(url).host;
    SoupMessage *m = soup_message_new(method.c_str(), url.c_str());
    if (!m) throw Failure(fmt("There is no connection to “%s”: %s.", host, "the address is not valid"));
    soup_message_set_flags(m, (SoupMessageFlags)(soup_message_get_flags(m) | SOUP_MESSAGE_NO_REDIRECT));
    SoupMessageHeaders *h = soup_message_get_request_headers(m);
    Str type;
    for (auto &[k, v] : headers) if (k == "Content-Type") type = v; else soup_message_headers_replace(h, k.c_str(), v.c_str());
    if (body) {
        GBytes *b = g_bytes_new(body->data(), body->size());
        soup_message_set_request_body_from_bytes(m, type.empty() ? nullptr : type.c_str(), b);
        g_bytes_unref(b);
    }
    Reply r;
    r.at = url;
    Err e;
    GInputStream *in = soup_session_send(session, m, nullptr, &e);
    if (in) {
        char buffer[65536];
        for (;;) {
            gssize n = g_input_stream_read(in, buffer, sizeof buffer, nullptr, &e);
            if (n <= 0) break;
            r.data.append(buffer, n);
            if (r.data.size() > MOST) { g_object_unref(in); g_object_unref(m); throw Failure("The server's answer is too large."); }
        }
        g_object_unref(in);
    }
    if (e) {
        Str why = e.text();
        GTlsCertificateFlags bad = soup_message_get_tls_peer_certificate_errors(m);
        g_object_unref(m);
        unreachable = true;
        if (bad) throw Failure(fmt("The identity of “%s” could not be verified: %s.", host, bad & G_TLS_CERTIFICATE_EXPIRED ? "certificate has expired" : bad & G_TLS_CERTIFICATE_BAD_IDENTITY ? "it is for another name" : "the certificate is not valid"));
        if (e.e->domain == G_TLS_ERROR) throw Failure(fmt("No secure connection to “%s” could be made.", host));
        if (e.e->domain == G_RESOLVER_ERROR) throw Failure(fmt("The server “%s” was not found.", host));
        if (e.is(G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) throw Failure(fmt("The server “%s” does not answer.", host));
        throw Failure(fmt("There is no connection to “%s”: %s.", host, why));
    }
    unreachable = false;
    r.status = soup_message_get_status(m);
    r.reason = soup_message_get_reason_phrase(m) ? soup_message_get_reason_phrase(m) : "";
    SoupMessageHeadersIter it;
    soup_message_headers_iter_init(&it, soup_message_get_response_headers(m));
    const char *k, *v;
    while (soup_message_headers_iter_next(&it, &k, &v)) {
        Str name = lower(k);
        if (name == "www-authenticate") r.offers.push_back(v); else r.headers.emplace(name, v);
    }
    g_object_unref(m);
    return r;
}

Str Client::sign(const Str &method, const Str &url)         // the Authorization header, in the way the server asked for
{
    if (user.empty() || !trusted(url)) return "";
    if (scheme == "digest") {
        Url p = split_url(url);
        Str uri = (p.path.empty() ? "/" : p.path) + (p.query.empty() ? "" : "?" + p.query);
        Str algo = nonce.count("algorithm") ? nonce["algorithm"] : "MD5";
        bool sha = swap_all(upper(algo), "-SESS", "") == "SHA-256";
        auto H = [&](const Str &s) { return take(g_compute_checksum_for_data(sha ? G_CHECKSUM_SHA256 : G_CHECKSUM_MD5, (const guchar *)s.data(), s.size())); };
        count++;
        Str nc = fmt("%08x", count), cn = fmt("%08x", g_random_int()) + fmt("%08x", g_random_int()), realm = nonce["realm"], n = nonce["nonce"];
        Str a1 = H(user + ":" + realm + ":" + password);
        if (upper(algo).ends_with("-SESS")) a1 = H(a1 + ":" + n + ":" + cn);
        static Re SEP("[ ,]+");
        Str a2 = H(method + ":" + uri), qop = has(SEP.split(nonce["qop"]), "auth") ? "auth" : "";
        Str v = H(!qop.empty() ? join(":", { a1, n, nc, cn, qop, a2 }) : join(":", { a1, n, a2 }));
        Str h = "Digest username=\"" + swap_all(user, "\"", "\\\"") + "\", realm=\"" + realm + "\", nonce=\"" + n + "\", uri=\"" + uri + "\", response=\"" + v + "\", algorithm=" + algo;
        if (!qop.empty()) h += ", qop=auth, nc=" + nc + ", cnonce=\"" + cn + "\"";
        if (!nonce["opaque"].empty()) h += ", opaque=\"" + nonce["opaque"] + "\"";
        return h;
    }
    if (scheme != "basic") return "";
    Str both = user + ":" + password;
    return "Basic " + take(g_base64_encode((const guchar *)both.data(), both.size()));
}

/* Learn from a 401 how to sign.  False if there is nothing new to try. */
bool Client::challenge(const Reply &r)
{
    static Re DIGEST("\\bDigest\\s+(.*)", "i"), PAIR("(\\w+)=(?:\"([^\"]*)\"|([^\\s,]+))"), BASIC("\\bBasic\\b", "i");
    for (auto &o : r.offers) {
        Match m = DIGEST.search(o);
        if (!m) continue;
        std::map<Str, Str> n;
        Str rest = m[1];
        for (auto &p : PAIR.all(rest)) n[lower(p[1])] = !p[2].empty() ? p[2] : p[3];
        if (!n.count("nonce")) continue;
        bool again = scheme == "digest" && lower(n["stale"]) != "true";
        scheme = "digest"; nonce = n; count = 0;
        return !again;
    }
    for (auto &o : r.offers) if (BASIC.search(o) && scheme != "basic") { scheme = "basic"; return true; }
    return false;
}

Client::Reply Client::ask(const Str &method, const Str &to_, const Str *body, const std::map<Str, Str> &headers, bool unchanged_ok)
{
    Str url = join_url(base, to_);
    std::map<Str, Str> head{ { "User-Agent", "Calendar/1.0 (CalDAV)" } };
    for (auto &[k, v] : headers) head[k] = v;
    int hops = 0, tries = 0;
    for (;;) {
        std::map<Str, Str> h = head;
        if (Str s = sign(method, url); !s.empty()) h["Authorization"] = s;
        Reply r = once(method, url, body, h);
        int status = r.status;
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && r.headers.count("location")) {
            Str to = join_url(url, r.headers["location"]), s = split_url(to).scheme;
            if (++hops > 6 || (s != "http" && s != "https")) throw Failure("The server sends requests round in circles.");
            if (split_url(url).scheme == "https" && s == "http") throw Failure("The server wants to go on without encryption.");
            url = to; continue;
        }
        if (status == 401) {
            tries++;
            if (!user.empty() && trusted(url) && tries < 4 && challenge(r)) continue;
            throw Failure("The server did not accept the name or password.", 401, Failure::DENIED);
        }
        if (status == 200 || status == 201 || status == 204 || status == 207 || (unchanged_ok && status == 304)) { r.at = url; return r; }
        if (status == 404 || status == 410) throw Failure("The server has nothing at that address.", status, Failure::GONE);
        if (status == 412) throw Failure("It was changed on the server in the meantime.", status, Failure::CHANGED);
        if (status == 403) throw Failure("The server does not allow this.", status);
        if (status == 507) throw Failure("There is no space left on the server.", status);
        throw Failure(fmt("The server answered “%d %s”.", status, r.reason.empty() ? "error" : r.reason), status);
    }
}

/* ---- WebDAV ---- */
using Doc = std::shared_ptr<xmlDoc>;
struct Client::Row { Str url; std::map<Str, xmlNode *> props; Doc doc; };

static Str tag_of(const xmlNode *n) { return (n->ns && n->ns->href ? "{" + Str((const char *)n->ns->href) + "}" : Str()) + (const char *)n->name; }
static Vec<xmlNode *> kids(const xmlNode *n, View tag = "")
{
    Vec<xmlNode *> v;
    for (xmlNode *k = n ? n->children : nullptr; k; k = k->next) if (k->type == XML_ELEMENT_NODE && (tag.empty() || tag_of(k) == tag)) v.push_back(k);
    return v;
}
static xmlNode *kid(const xmlNode *n, View tag) { auto v = kids(n, tag); return v.empty() ? nullptr : v[0]; }
static Str text_of(const xmlNode *n)                        // .text: what comes before the first element inside
{
    Str out;
    for (xmlNode *k = n ? n->children : nullptr; k && k->type != XML_ELEMENT_NODE; k = k->next) if ((k->type == XML_TEXT_NODE || k->type == XML_CDATA_SECTION_NODE) && k->content) out += (const char *)k->content;
    return out;
}
static xmlNode *below(const xmlNode *n, View tag)
{
    for (auto *k : kids(n)) { if (tag_of(k) == tag) return k; if (auto *x = below(k, tag)) return x; }
    return nullptr;
}
static void responses(xmlNode *n, Vec<xmlNode *> &out) { if (tag_of(n) == D "response") out.push_back(n); for (auto *k : kids(n)) responses(k, out); }

Vec<Client::Row> Client::dav(const Str &method, const Str &url, const Str &body, int depth)
{
    Str all = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n" + body;
    Reply r = ask(method, url, &all, { { "Content-Type", "application/xml; charset=utf-8" }, { "Depth", std::to_string(depth) } });
    Doc doc(xmlReadMemory(r.data.data(), (int)r.data.size(), nullptr, nullptr, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING), xmlFreeDoc);
    if (!doc || !xmlDocGetRootElement(doc.get())) throw Failure("The server does not seem to be a calendar server.");
    Vec<xmlNode *> found;
    responses(xmlDocGetRootElement(doc.get()), found);
    Vec<Row> out;
    for (auto *x : found) {
        Str href = text_of(kid(x, D "href"));
        if (href.empty()) continue;
        Row row{ join_url(r.at, strip(href)), {}, doc };
        for (auto *s : kids(x, D "propstat")) {
            xmlNode *status = kid(s, D "status");
            if (status && !text_of(status).empty() && !has(text_of(status), " 200")) continue;
            for (auto *p : kids(s, D "prop")) for (auto *e : kids(p)) row.props[tag_of(e)] = e;
        }
        out.push_back(row);
    }
    return out;
}

/* ---- finding the calendars ---- */
Strs Client::principal()                                    // the folders of the person's calendars, by the ways in the standard
{
    Str body = "<d:propfind " NS "><d:prop><d:current-user-principal/><c:calendar-home-set/><d:resourcetype/></d:prop></d:propfind>";
    Str failed;
    Str host = split_url(base).host;
    Strs ways;
    for (auto &u : { base, Str("/.well-known/caldav"), Str("/remote.php/dav/"), Str("/dav/"), Str("/caldav/"), Str("/") }) if (!has(ways, u)) ways.push_back(u);
    auto homes = [](const Str &at, const xmlNode *home) { Strs v; for (auto *h : kids(home, D "href")) if (!text_of(h).empty()) v.push_back(join_url(at, strip(text_of(h)))); return v; };
    for (auto &u : ways) {
        Vec<Row> rows;
        try { rows = dav("PROPFIND", u, body); }
        catch (const Failure &e) {
            if (e.kind == Failure::DENIED) throw;
            if (!e.code && u == base && unreachable) throw;  // nobody there: no use asking again
            if (failed.empty()) failed = e.what();
            continue;
        }
        for (auto &row : rows) {
            auto get = [&](const char *t) { auto i = row.props.find(t); return i == row.props.end() ? nullptr : i->second; };
            xmlNode *home = get(C "calendar-home-set");
            if (home && !text_of(kid(home, D "href")).empty()) return homes(row.url, home);
            Str me = text_of(kid(get(D "current-user-principal"), D "href"));
            if (!me.empty()) for (auto &q : dav("PROPFIND", join_url(row.url, strip(me)), body)) {
                auto i = q.props.find(C "calendar-home-set");
                if (i != q.props.end()) return homes(q.url, i->second);
            }
            if (kid(get(D "resourcetype"), C "calendar")) return { row.url };
        }
    }
    throw Failure("No calendars were found at “" + host + "”. " + failed);
}

Vec<Found> Client::calendars()
{
    Str body = "<d:propfind " NS "><d:prop><d:resourcetype/><d:displayname/><a:calendar-color/><cs:getctag/><d:sync-token/><c:supported-calendar-component-set/><d:current-user-privilege-set/></d:prop></d:propfind>";
    static Re COLOR("^#[0-9a-fA-F]{6}");
    Vec<Found> out;
    for (auto &home : principal()) for (auto &row : dav("PROPFIND", home, body, 1)) {
        auto get = [&](const char *t) { auto i = row.props.find(t); return i == row.props.end() ? nullptr : i->second; };
        if (!kid(get(D "resourcetype"), C "calendar") || !trusted(row.url)) continue;
        if (xmlNode *sets = get(C "supported-calendar-component-set"); sets && !kids(sets).empty()) {
            bool events = false;
            for (auto *c : kids(sets)) { xmlChar *n = xmlGetProp(c, (const xmlChar *)"name"); if (n) { events |= upper((const char *)n) == "VEVENT"; xmlFree(n); } }
            if (!events) continue;                          // to-do lists
        }
        xmlNode *rights = get(D "current-user-privilege-set");
        bool may = !rights;
        for (auto *t : { D "write", D "write-content", D "bind", D "all" }) may = may || below(rights, t);
        auto txt = [&](const char *t) { return strip(text_of(get(t))); };
        Str color = txt(A "calendar-color"), name = txt(D "displayname");
        Match m = COLOR.match(color);
        if (name.empty()) name = unquote(rpartition(rstrip(row.url, "/"), "/").b);
        Found f{ row.url, name, m ? lower(m[0]) : "", !txt(CS "getctag").empty() ? txt(CS "getctag") : txt(D "sync-token"), !may };
        auto i = std::find_if(out.begin(), out.end(), [&](const Found &x) { return x.url == f.url; });
        if (i == out.end()) out.push_back(f); else *i = f;
    }
    return out;
}

/* ---- events ---- */
Vec<std::pair<Str, Str>> Client::tags(const Str &url)
{
    Vec<std::pair<Str, Str>> out;
    Str me = rstrip(join_url(base, url), "/");
    for (auto &row : dav("PROPFIND", url, "<d:propfind " NS "><d:prop><d:getetag/><d:resourcetype/></d:prop></d:propfind>", 1)) {
        auto get = [&](const char *t) { auto i = row.props.find(t); return i == row.props.end() ? nullptr : i->second; };
        if (rstrip(row.url, "/") == me || kid(get(D "resourcetype"), D "collection")) continue;
        Str tag = strip(text_of(get(D "getetag")));
        auto i = std::find_if(out.begin(), out.end(), [&](auto &x) { return x.first == row.url; });
        if (i == out.end()) out.push_back({ row.url, tag }); else i->second = tag;
    }
    return out;
}

Vec<Fetched> Client::fetch(const Str &url, const Strs &wanted)
{
    Vec<Fetched> out;
    for (size_t n = 0; n < wanted.size(); n += 60) {
        Str hrefs;
        for (size_t i = n; i < wanted.size() && i < n + 60; i++) hrefs += "<d:href>" + swap_all(swap_all(split_url(wanted[i]).path, "&", "&amp;"), "<", "&lt;") + "</d:href>";
        for (auto &row : dav("REPORT", url, "<c:calendar-multiget " NS "><d:prop><d:getetag/><c:calendar-data/></d:prop>" + hrefs + "</c:calendar-multiget>", 1)) {
            auto get = [&](const char *t) { auto i = row.props.find(t); return i == row.props.end() ? nullptr : i->second; };
            Str data = text_of(get(C "calendar-data"));
            if (!data.empty()) out.push_back({ row.url, strip(text_of(get(D "getetag"))), data });
        }
    }
    return out;
}

Str Client::put(const Str &url, const Str &text, const std::optional<Str> &etag)
{
    std::map<Str, Str> head{ { "Content-Type", "text/calendar; charset=utf-8" } };
    if (!etag) head["If-None-Match"] = "*"; else if (!etag->empty()) head["If-Match"] = *etag;
    Reply r = ask("PUT", url, &text, head);
    return r.headers["etag"];
}

void Client::del(const Str &url, const Str &etag)
{
    std::map<Str, Str> head;
    if (!etag.empty()) head["If-Match"] = etag;
    try { ask("DELETE", url, nullptr, head); } catch (const Failure &e) { if (e.kind != Failure::GONE) throw; }
}

std::optional<std::pair<Str, Str>> Client::download(const Str &tag)
{
    std::map<Str, Str> head;
    if (!tag.empty()) head["If-None-Match"] = tag;
    Reply r = ask("GET", base, nullptr, head, true);
    if (r.status == 304) return std::nullopt;
    return std::pair{ r.data, r.headers["etag"] };
}
}
