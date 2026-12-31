#include "calstore.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <future>
#include <sys/file.h>
#include <unistd.h>

namespace calstore {
const Strs COLORS = { "#1f6fd6", "#d0342c", "#3a9d3f", "#e08a1e", "#8b4fc4", "#0f9a9a", "#c2458f", "#7a6a55" };
const char *const LOCAL = "local", *const DAV = "dav", *const FEED = "feed";

Str folder() { return path_join(user_data(), "cheetah", "calendars"); }

void write(const Str &path, const Str &text) { replace_file(path, text); }

/* ---- passwords: libsecret, loaded when it is needed, as far as it is used here ---- */
namespace {
struct Schema { const char *name; int flags; struct { const char *name; int type; } attributes[32]; int reserved; gpointer reserved_[7]; };
const Schema SCHEMA = { "org.cheetah.Calendar", 0, { { "account", 0 } }, 0, {} };
struct Secret {
    GList *(*search)(void *, const Schema *, GHashTable *, int, GCancellable *, GError **);
    void *(*item_secret)(void *);
    const char *(*value_text)(void *);
    void (*value_unref)(void *);
    gboolean (*store)(const Schema *, GHashTable *, const char *, const char *, const char *, GCancellable *, GError **);
    gboolean (*clear)(const Schema *, GHashTable *, GCancellable *, GError **);
};
const Secret *secret()
{
    static Secret s;
    static bool loaded = false, tried = false;
    if (tried) return loaded ? &s : nullptr;
    tried = true;
    void *h = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!h) return nullptr;
    bool all = true;
    auto one = [&](auto &f, const char *name) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(h, name)); all &= f != nullptr; };
    one(s.search, "secret_service_search_sync"); one(s.item_secret, "secret_item_get_secret"); one(s.value_text, "secret_value_get_text"); one(s.value_unref, "secret_value_unref");
    one(s.store, "secret_password_storev_sync"); one(s.clear, "secret_password_clearv_sync");
    loaded = all;
    return all ? &s : nullptr;
}
std::mutex keys;
std::map<Str, Str> memory;
struct Attributes {
    Str id;
    GHashTable *t = g_hash_table_new(g_str_hash, g_str_equal);
    explicit Attributes(const Str &i) : id(i) { g_hash_table_insert(t, (gpointer)"account", (gpointer)id.c_str()); }
    ~Attributes() { g_hash_table_unref(t); }
};
}

static std::optional<Str> remembered(const Str &id) { std::lock_guard l(keys); auto i = memory.find(id); return i == memory.end() ? std::nullopt : std::optional<Str>(i->second); }
static void remember(const Str &id, const std::optional<Str> &p) { std::lock_guard l(keys); if (p) memory[id] = *p; else memory.erase(id); }

void remember_password(const Str &id, const Str &text) { remember(id, text); }

std::optional<Str> password(const Json &a, bool ask)
{
    Str id = a["id"].text();
    if (auto p = remembered(id)) return p;
    auto *s = secret();
    if (!s) return std::nullopt;
    Attributes at(id);
    Err e;
    GList *found = s->search(nullptr, &SCHEMA, at.t, ask ? 4 | 8 : 8, nullptr, &e);       // UNLOCK, LOAD_SECRETS
    std::optional<Str> out;
    for (GList *i = found; i && !out; i = i->next) if (void *v = s->item_secret(i->data)) {
        if (const char *t = s->value_text(v)) out = t;
        s->value_unref(v);
    }
    g_list_free_full(found, g_object_unref);
    if (e) g_print("calendar: keyring: %s\n", e.text().c_str());
    if (out) remember(id, out);
    return out;
}

bool set_password(const Json &a, const Str &text)
{
    Str id = a["id"].text();
    remember(id, text);
    auto *s = secret();
    if (!s) return false;
    Attributes at(id);
    Err e;
    Str label = "Calendar: " + a["user"].text() + " at " + a["name"].text();
    bool ok = s->store(&SCHEMA, at.t, "default", label.c_str(), text.c_str(), nullptr, &e);
    if (e) g_print("calendar: keyring: %s\n", e.text().c_str());
    return ok;
}

void forget_password(const Json &a)
{
    Str id = a["id"].text();
    remember(id, std::nullopt);
    auto *s = secret();
    if (!s) return;
    Attributes at(id);
    Err e;
    s->clear(&SCHEMA, at.t, nullptr, &e);
    if (e) g_print("calendar: keyring: %s\n", e.text().c_str());
}

/* ---- calendars ---- */
static Str new_id() { return swap_all(take(g_uuid_string_random()), "-", "").substr(0, 12); }

Calendar::Calendar(Store *s, const Json &d) : store(s)
{
    id = d["id"].text(); if (id.empty()) id = new_id();
    kind = d["kind"].text(LOCAL); name = d["name"].text("Calendar"); color = d["color"].text(); if (color.empty()) color = COLORS[0];
    account = d["account"].text(); url = d["url"].text(); tag = d["tag"].text();
    readonly = d["readonly"].truth(); shown = d.has("shown") ? d["shown"].truth() : true;
    if (d["items"].kind == Json::DICT) items = d["items"];
}

Str Calendar::dir() const { return path_join(store->dir, id); }

Json Calendar::data() const
{
    return Json::object({ { "id", id }, { "kind", kind }, { "name", name }, { "color", color }, { "account", account }, { "url", url }, { "readonly", readonly }, { "shown", shown }, { "tag", tag }, { "items", items } });
}

ical::ResP Calendar::find(const Str &n) const { for (auto &x : res) if (x.first == n) return x.second; return nullptr; }
void Calendar::set(const Str &n, ical::ResP r) { for (auto &x : res) if (x.first == n) { x.second = r; return; } res.emplace_back(n, r); }

static Vec<ical::ResP> all_of(const Str &data)
{
    Vec<ical::ResP> out;
    for (auto &c : ical::parse(data)) for (auto &r : ical::Resource::split(c)) out.push_back(r);
    return out;
}

void Calendar::load()
{
    if (!is_dir(dir())) return;
    for (auto &n : list_dir(dir())) {
        if (!n.ends_with(".ics") || items[n]["state"].text() == "delete") continue;
        try {
            Str data = read_file(path(n));
            if (kind == FEED) { res.clear(); int k = 0; for (auto &r : all_of(data)) res.emplace_back(std::to_string(k++), r); }
            else set(n, std::make_shared<ical::Resource>(ical::parse(data)[0]));
        } catch (const Trouble &e) { g_print("calendar: %s: %s\n", path(n).c_str(), e.what()); }
    }
}

void Calendar::keep(const Str &n, const Str &text)
{
    make_dirs(dir()); write(path(n), text);
    try { set(n, std::make_shared<ical::Resource>(ical::parse(text)[0])); } catch (const ical::Bad &) { forget(n); }
}

void Calendar::lose(const Str &n)
{
    forget(n); items.remove(n);
    unlink(path(n).c_str());
}

Str Calendar::name_of(const ical::ResP &r) const { for (auto &[n, x] : res) if (x == r || x->uid == r->uid) return n; return ""; }
bool Calendar::waiting() const { for (auto &[n, i] : items.dict) if (!i["state"].text().empty()) return true; return false; }

/* ---- the store ---- */
Store::Store(const Str &where) : dir(where.empty() ? folder() : where) { load(); }

void Store::load()
{
    Json d = Json::object();
    Str p = path_join(dir, "calendars.json");
    if (exists(p)) try { d = Json::parse(read_file(p)); } catch (const Trouble &e) { g_print("calendar: %s\n", e.what()); }
    accounts.clear(); calendars.clear(); cache.clear();
    for (auto &a : d["accounts"].list) accounts.push_back(std::make_shared<Json>(a));
    for (auto &c : d["calendars"].list) calendars.push_back(std::make_shared<Calendar>(this, c));
    for (auto &c : calendars) c->load();
}

void Store::start() { if (calendars.empty()) add_named("Home"); }

void Store::save()
{
    ::stop(saver);                                          // also when called before its time
    make_dirs(dir, 0700);
    Vec<Json> as, cs;
    for (auto &a : accounts) as.push_back(*a);
    for (auto &c : calendars) cs.push_back(c->data());
    try {
        write(path_join(dir, "calendars.json"), Json::object({ { "accounts", Json::array(as) }, { "calendars", Json::array(cs) } }).dump(1));
        write_upcoming();
    } catch (const Trouble &e) { g_print("calendar: %s\n", e.what()); }
}

void Store::changed()
{
    cache.clear();
    if (!saver) saver = after(400, [this] { save(); });
    auto all = listeners;
    for (auto *f : all) (*f)();
}

void Store::flush() { if (saver) { ::stop(saver); save(); } }

Account Store::account(const Str &id) const { for (auto &a : accounts) if ((*a)["id"].text() == id) return a; return nullptr; }

Vec<ical::OccP> Store::occurrences(const When &lo, const When &hi, bool hidden)
{
    std::tuple<int64_t, int64_t, bool> k{ lo.stamp(), hi.stamp(), hidden };
    if (auto i = cache.find(k); i != cache.end()) return i->second;
    Vec<ical::OccP> out;
    for (auto &c : calendars) {
        if (!(c->shown || hidden)) continue;
        for (auto &[n, r] : c->res) {
            try { for (auto &o : r->occurrences(lo, hi)) { o->calendar = c.get(); o->held = c; out.push_back(o); } }
            catch (const std::exception &e) { g_print("calendar: event %s: %s\n", r->uid.c_str(), e.what()); }
        }
    }
    if (cache.size() > 30) cache.clear();
    std::stable_sort(out.begin(), out.end(), ical::before);
    return cache[k] = out;
}

/* ---- changing ---- */
static Str free_color(const Vec<CalP> &have, const Str &otherwise)
{
    for (auto &k : COLORS) if (std::none_of(have.begin(), have.end(), [&](const CalP &c) { return c->color == k; })) return k;
    return otherwise;
}

CalP Store::add(Json d)
{
    if (d["color"].text().empty()) d.set("color", free_color(calendars, COLORS[calendars.size() % COLORS.size()]));
    CalP c = std::make_shared<Calendar>(this, d);
    calendars.push_back(c); changed();
    return c;
}

void Store::remove(const CalP &cal)
{
    std::erase(calendars, cal);
    remove_tree(cal->dir()); changed();
}

void Store::remove_account(const Account &a)
{
    std::erase(accounts, a);
    auto all = calendars;
    for (auto &c : all) if (c->account == (*a)["id"].text()) remove(c);
    thread([a = *a] { forget_password(a); });
    changed();
}

static Json item(const Str &url, const Json &etag, const Str &state, int64_t gen) { return Json::object({ { "url", url }, { "etag", etag }, { "state", state }, { "gen", gen } }); }
static Str file_name(const Str &of) { return take(g_compute_checksum_for_string(G_CHECKSUM_SHA1, of.c_str(), -1)).substr(0, 24) + ".ics"; }

void Store::put(const CalP &cal, const ical::ResP &res)
{
    Str n = cal->name_of(res);
    if (n.empty()) for (auto &[k, i] : cal->items.dict) if (i["state"].text() == "delete" && i["uid"].text() == res->uid) { n = k; break; }   // back before the server heard it was gone
    if (n.empty()) { n = file_name(res->uid); cal->items.set(n, item("", Json(), "", 0)); }
    if (!cal->items.has(n)) cal->items.set(n, item("", Json(), "", 0));
    Json &it = cal->items.at(n);
    if (cal->kind == DAV) { it.set("state", "put"); it.set("gen", it["gen"].whole() + 1); }
    try { cal->keep(n, res->write()); } catch (const Trouble &e) { g_print("calendar: %s\n", e.what()); }
    changed(); push();
}

void Store::del(const CalP &cal, const ical::ResP &res)
{
    Str n = cal->name_of(res);
    if (n.empty()) return;
    if (cal->kind == DAV && !cal->items[n]["url"].text().empty()) {      // the file goes when the server knows
        cal->forget(n);
        Json &it = cal->items.at(n);
        it.set("state", "delete"); it.set("uid", res->uid); it.set("gen", it["gen"].whole() + 1);
    } else cal->lose(n);
    changed(); push();
}

int Store::import_text(const CalP &cal, const Str &data)
{
    auto rs = all_of(data);
    for (auto &r : rs) put(cal, r);
    return (int)rs.size();
}

Str Store::export_text(const Calendar &cal) const            // everything in a calendar as one text
{
    ical::Comp out("VCALENDAR", { ical::Prop("VERSION", "2.0"), ical::Prop("PRODID", ical::PRODID), ical::Prop("X-WR-CALNAME", ical::escape(cal.name)) });
    std::set<Str> seen;
    for (auto &[n, r] : cal.res) for (auto &k : r->cal->kids) {
        if (k->name == "VTIMEZONE") { if (seen.insert(k->text("TZID")).second) out.kids.insert(out.kids.begin(), k); }
        else out.kids.push_back(k);
    }
    return out.write();
}

/* ---- servers ---- */
/* Runs on the main thread and waits, so that only that one touches the store. */
template <class F> static void there(F f)
{
    if (on_main()) { f(); return; }
    std::promise<void> done;
    idle_([&] { try { f(); done.set_value(); } catch (...) { done.set_exception(std::current_exception()); } return false; }, G_PRIORITY_DEFAULT);
    done.get_future().get();
}

void Store::push()
{
    bool any = std::any_of(calendars.begin(), calendars.end(), [](const CalP &c) { return c->waiting(); });
    if (any && g_main_depth() > 0) after(800, [this, here = std::weak_ptr(alive)] { if (!here.expired()) sync(); });
}

void Store::sync(std::function<void()> done, bool ask)
{
    if (busy) {
        again = true;
        if (done) after(300, [this, done, here = std::weak_ptr(alive)] { if (here.expired()) return false; if (busy) return true; done(); return false; });
        return;
    }
    busy = true; again = false;
    { auto all = listeners; for (auto *f : all) (*f)(); }
    thread([this, done, ask, here = std::weak_ptr(alive)] {
        Vec<Problem> found;
        try { found = sync_now(ask); }
        catch (const std::exception &e) {                    // whatever it was, the program must not wait for ever
            g_printerr("calendar: %s\n", e.what());
            found = { { "Calendar", fmt("Something went wrong: %s.", Str(e.what())) } };
        }
        idle_([this, done, found, here] {
            if (here.expired()) return false;
            busy = false; problems = found;
            changed();
            if (done) done();
            if (again) sync();
            return false;
        }, G_PRIORITY_DEFAULT);
    });
}

Vec<Problem> Store::sync_now(bool ask)
{
    make_dirs(dir, 0700);
    Vec<Problem> out;
    int lock = open(path_join(dir, ".lock").c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (lock < 0) throw Trouble(g_strerror(errno));
    struct Closer { int fd; ~Closer() { close(fd); } } closer{ lock };
    if (flock(lock, LOCK_EX | LOCK_NB)) return out;          // another process is at it
    Vec<Account> all;
    there([&] { all = accounts; });
    for (auto &a : all) {
        Json acc;
        there([&] { acc = *a; });
        try {
            auto p = password(acc, ask);
            if (!p) throw caldav::Failure("The password for “" + acc["name"].text() + "” is needed.", 401, caldav::Failure::DENIED);
            caldav::Client client(acc["url"].text(), acc["user"].text(), *p);
            sync_account(a, client, out);
        } catch (const caldav::Failure &e) {
            if (e.kind == caldav::Failure::DENIED) remember(acc["id"].text(), std::nullopt);
            out.push_back({ acc["name"].text(), e.what(), a, nullptr, e.kind == caldav::Failure::DENIED });
        }
    }
    Vec<CalP> feeds;
    there([&] { for (auto &c : calendars) if (c->kind == FEED) feeds.push_back(c); });
    for (auto &cal : feeds) {
        try { sync_feed(cal); }
        catch (const caldav::Failure &e) { out.push_back({ cal->name, e.what(), nullptr, cal }); }
    }
    return out;
}

void Store::sync_feed(const CalP &cal)
{
    Str url, tag;
    there([&] { url = cal->url; tag = exists(cal->path("feed.ics")) ? cal->tag : Str(); });
    caldav::Client client(url);
    auto got = client.download(tag);
    if (!got) return;
    there([&] {
        Vec<ical::ResP> res;
        try { res = all_of(got->first); } catch (const ical::Bad &) { throw caldav::Failure("There is no calendar at that address."); }
        make_dirs(cal->dir());
        Str text = got->first.starts_with("\xef\xbb\xbf") ? got->first.substr(3) : got->first;
        write(cal->path("feed.ics"), valid(text)); cal->tag = got->second;
        cal->res.clear();
        int k = 0;
        for (auto &r : res) cal->res.emplace_back(std::to_string(k++), r);
    });
}

void Store::sync_account(const Account &a, caldav::Client &client, Vec<Problem> &out)
{
    Str id;
    Vec<std::pair<CalP, Str>> changes;
    there([&] {
        id = (*a)["id"].text();
        for (auto &c : calendars) if (c->account == id) for (auto &[n, i] : c->items.dict) if (!i["state"].text().empty()) changes.push_back({ c, n });
    });
    for (auto &[cal, n] : changes) send(cal, n, client, out);
    Vec<caldav::Found> found = client.calendars();
    Vec<std::pair<CalP, Str>> pulls;                        // the calendar, and the server's tag of it
    there([&] {
        Vec<CalP> mine;
        for (auto &c : calendars) if (c->account == id) mine.push_back(c);
        for (auto &f : found) {
            auto i = std::find_if(mine.begin(), mine.end(), [&](const CalP &c) { return c->url == f.url; });
            CalP c = i == mine.end() ? nullptr : *i;
            if (!c) {
                bool ignored = false;
                for (auto &u : (*a)["ignored"].list) ignored |= u.text() == f.url;
                if (ignored) continue;
                c = std::make_shared<Calendar>(this, Json::object({ { "kind", DAV }, { "account", id }, { "url", f.url }, { "name", f.name }, { "color", f.color.empty() ? free_color(calendars, COLORS[0]) : f.color } }));
                calendars.push_back(c); mine.push_back(c);
            }
            c->name = f.name; c->readonly = f.readonly;
        }
        for (auto &c : mine) {
            auto f = std::find_if(found.begin(), found.end(), [&](auto &x) { return x.url == c->url; });
            if (f == found.end()) {
                if (!c->waiting()) { std::erase(calendars, c); remove_tree(c->dir()); }
            } else if (f->tag.empty() || f->tag != c->tag) pulls.push_back({ c, f->tag });
        }
    });
    for (auto &[cal, tag] : pulls) {
        pull(cal, client);
        there([&] { cal->tag = cal->waiting() ? Str() : tag; });
    }
}

void Store::pull(const CalP &cal, caldav::Client &client)
{
    Str url;
    there([&] { url = cal->url; });
    auto tags = client.tags(url);
    std::map<Str, Str> have;                                // server address -> file name
    Strs wanted;
    there([&] {
        for (auto &[n, i] : cal->items.dict) if (!i["url"].text().empty()) have[i["url"].text()] = n;
        for (auto &[u, t] : tags) {
            auto h = have.find(u);
            if (h == have.end() || (cal->items[h->second]["state"].text().empty() && (t.empty() || cal->items[h->second]["etag"].text() != t))) wanted.push_back(u);
        }
    });
    auto fresh = client.fetch(url, wanted);
    there([&] {
        std::map<Str, Str> server(tags.begin(), tags.end());
        for (auto &f : fresh) {
            Str n = have.count(f.url) ? have[f.url] : file_name(f.url);
            if (!cal->items[n]["state"].text().empty()) continue;       // changed here in the meantime
            int64_t gen = cal->items[n]["gen"].whole();
            cal->items.set(n, item(f.url, f.etag.empty() ? server[f.url] : f.etag, "", gen));
            cal->keep(n, f.text);
        }
        for (auto &[u, n] : have) if (!server.count(u) && cal->items.has(n) && cal->items[n]["state"].text().empty()) cal->lose(n);
    });
}

/* Take one change to the server. */
void Store::send(const CalP &cal, const Str &name, caldav::Client &client, Vec<Problem> &out)
{
    Str state, url, text, curl;
    int64_t gen = 0;
    std::optional<Str> etag;
    ical::ResP res;                                          // used on the main thread only
    bool go = false;
    there([&] {
        const Json &it = cal->items[name];
        state = it["state"].text();
        if (state.empty()) return;
        go = true; gen = it["gen"].whole(); curl = cal->url;
        if (it["etag"].kind == Json::TEXT) etag = it["etag"].s;
        res = cal->find(name);
        url = !it["url"].text().empty() ? it["url"].text() : rstrip(cal->url, "/") + "/" + name;
        if (res) text = res->write();
    });
    if (!go) return;
    bool have = !text.empty();
    auto settled = [&](const Str &tag) {
        there([&] {
            Json &it = cal->items.at(name);
            it.set("url", url); it.set("etag", tag);
            if (it["gen"].whole() == gen) it.set("state", "");
        });
    };
    try {
        if (state == "delete") {
            client.del(url, etag.value_or(""));
            there([&] {
                if (cal->items[name]["gen"].whole() == gen) cal->lose(name);
                else { Json &it = cal->items.at(name); it.set("url", ""); it.set("etag", Json()); }        // it is back already
            });
        } else if (have) settled(client.put(url, text, etag));
    } catch (const caldav::Failure &e) {
        if (e.kind == caldav::Failure::CHANGED) {
            auto theirs = client.fetch(curl, { url });
            if (state == "delete") {                         // they changed it, so it stays
                there([&] {
                    Json &it = cal->items.at(name); it.set("state", ""); it.set("etag", "");
                    if (!theirs.empty()) cal->keep(name, theirs[0].text);
                });
                out.push_back({ cal->name, "An event you deleted was changed on the server, so it has been kept.", nullptr, cal });
            } else if (theirs.empty()) settled(client.put(url, text, std::nullopt));        // they deleted it, we changed it
            else {
                Str mine_name, summary = "An event";
                bool same = false;
                there([&] {
                    if (strip(theirs[0].text) == strip(text)) { Json &it = cal->items.at(name); it.set("state", ""); it.set("etag", theirs[0].etag); same = true; return; }
                    ical::ResP mine = res->copy();
                    Str uid = ical::new_uid();
                    for (auto &x : mine->cal->sub("VEVENT")) { x->put("UID", uid); x->put_text("SUMMARY", x->text("SUMMARY") + " (my version)"); }
                    mine->uid = uid; mine_name = file_name(uid);
                    cal->items.set(mine_name, item("", Json(), "put", 1)); cal->keep(mine_name, mine->write());
                    Json &it = cal->items.at(name); it.set("state", ""); it.set("etag", theirs[0].etag); cal->keep(name, theirs[0].text);
                    if (res->master()) summary = res->master()->text("SUMMARY");
                });
                if (same) return;
                send(cal, mine_name, client, out);
                out.push_back({ cal->name, "“" + summary + "” was changed here and on the server. Both versions have been kept.", nullptr, cal });
            }
        } else if (e.code == 400 || e.code == 403 || e.code == 409 || e.code == 413 || e.code == 415) {          // the server will never take it
            there([&] {
                Json &it = cal->items.at(name); it.set("state", "");
                if (!it["url"].text().empty()) it.set("etag", "?");             // fetch theirs again
                else cal->lose(name);
            });
            out.push_back({ cal->name, Str("A change was refused by the server and has been taken back. ") + e.what(), nullptr, cal });
        } else throw;
    }
}

/* ---- for the menu bar ---- */
void Store::write_upcoming()
{
    When now = ical::now();
    Date day = now.date();
    When lo = ical::start_of(day.with_day(1) - 7), hi = ical::start_of(day + 70);
    std::map<Str, Vec<Json>> days;
    Vec<Str> order;
    struct Remind { int64_t at; Json j; };
    Vec<Remind> remind;
    for (auto &o : occurrences(lo, hi)) {
        Date d = std::max(o->first(), lo.date()), last = std::min(o->last(), hi.date());
        for (; d <= last; d = d + 1) {
            Str when = o->all_day() || d != o->first() ? "" : o->start.in(ical::local()).text("%H:%M");
            Str k = d.iso();
            if (!days.count(k)) order.push_back(k);
            days[k].push_back(Json::array({ when, cut(o->title(), 0, 80), calendar_of(*o)->color }));
        }
        if (ical::instant(o->start) < now - ::DAY) continue;
        for (auto &t : ical::reminder_times(*o))
            if (now - 12 * HOUR < t && t < now + 16 * ::DAY)
                remind.push_back({ t.stamp(), Json::object({ { "at", t.stamp() }, { "start", ical::instant(o->start).stamp() }, { "all_day", o->all_day() }, { "title", cut(o->title(), 0, 120) }, { "place", cut(o->comp->text("LOCATION"), 0, 120) } }) });
    }
    std::stable_sort(remind.begin(), remind.end(), [](const Remind &a, const Remind &b) { return a.at < b.at; });
    Vec<std::pair<Str, Json>> by;
    for (auto &k : order) by.emplace_back(k, Json::array(days[k]));
    Vec<Json> rs;
    for (auto &r : remind) rs.push_back(r.j);
    bool servers = !accounts.empty() || std::any_of(calendars.begin(), calendars.end(), [](const CalP &c) { return c->kind == FEED; });
    write(path_join(dir, "upcoming.json"), Json::object({ { "made", (int64_t)::now() }, { "servers", servers }, { "days", Json::object(by) }, { "reminders", Json::array(rs) } }).dump());
}
}
