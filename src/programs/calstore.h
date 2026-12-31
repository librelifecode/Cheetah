/* The calendars on this computer, and keeping them in step with servers, as cheetah/calstore.py, which the menu bar
 * still uses on the same files.  Every event is a file under ~/.local/share/cheetah/calendars.  Changes are made there
 * first and sent afterwards.  If the same event was changed here and on the server, both versions are kept.
 *
 * All of the store belongs to the main thread; the thread that talks to servers asks it there. */
#pragma once
#include "caldav.h"
#include "ical.h"

namespace calstore {
extern const Strs COLORS;
extern const char *const LOCAL, *const DAV, *const FEED;
Str folder();
void write(const Str &path, const Str &text);               // through a new file beside it; throws Trouble

/* passwords: in the keyring if there is one, else only until the program ends.  An account is a JSON object. */
std::optional<Str> password(const Json &account, bool ask = true);     // with ask false a locked keyring is left alone
bool set_password(const Json &account, const Str &text);    // true if it will still be known next time
void forget_password(const Json &account);
void remember_password(const Str &id, const Str &text);       // until the program ends, without the keyring
using Account = std::shared_ptr<Json>;

struct Store;
struct Calendar : std::enable_shared_from_this<Calendar> {
    Store *store;
    Str id, kind, name, color, account, url, tag, error;
    bool readonly = false, shown = true;
    Json items = Json::object();                            // {file name: {url, etag, state, gen}}; state is "", "put" or "delete"
    Vec<std::pair<Str, ical::ResP>> res;                    // by file name, in the order they came
    Calendar(Store *s, const Json &d);
    Str dir() const;
    bool editable() const { return kind != FEED && !readonly; }
    Str path(const Str &n) const { return path_join(dir(), n); }
    Json data() const;
    void load();
    void keep(const Str &n, const Str &text);               // a text that cannot be read is kept, not shown
    void lose(const Str &n);
    ical::ResP find(const Str &n) const;
    void set(const Str &n, ical::ResP r);
    void forget(const Str &n) { std::erase_if(res, [&](auto &x) { return x.first == n; }); }
    Str name_of(const ical::ResP &r) const;                 // "" if it is not here
    bool waiting() const;                                   // has changes the server has not heard of
};
using CalP = std::shared_ptr<Calendar>;
inline const Calendar *calendar_of(const ical::Occ &o) { return (const Calendar *)o.calendar; }

struct Problem { Str name, text; Account account; CalP calendar; bool denied = false; };

struct Store {
    Str dir;
    Vec<std::function<void()> *> listeners;
    Vec<Account> accounts;
    Vec<CalP> calendars;
    bool busy = false, again = false;
    Vec<Problem> problems;
    explicit Store(const Str &where = "");
    ~Store() { flush(); }                                   // and no timer finds it gone: see alive
    void load();
    void start();                                           // the first calendar, for somebody who has none
    void save();
    void changed();
    void flush();
    Account account(const Str &id) const;
    Vec<ical::OccP> occurrences(const When &lo, const When &hi, bool hidden = false);   // sorted
    CalP add(Json d);
    CalP add_named(const Str &name) { return add(Json::object({ { "name", name } })); }
    void remove(const CalP &cal);
    void remove_account(const Account &a);
    void put(const CalP &cal, const ical::ResP &res);
    void del(const CalP &cal, const ical::ResP &res);
    int import_text(const CalP &cal, const Str &data);      // how many events a file added; throws ical::Bad
    Str export_text(const Calendar &cal) const;
    void push();
    void sync(std::function<void()> done = nullptr, bool ask = true);   // brings everything up to date on a thread
    Vec<Problem> sync_now(bool ask = true);                 // talks to every server
    void write_upcoming();                                  // for the menu bar, which must not have to read all this
private:
    std::map<std::tuple<int64_t, int64_t, bool>, Vec<ical::OccP>> cache;
    guint saver = 0;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);   // what waits for later looks here first
    void sync_feed(const CalP &cal);
    void sync_account(const Account &a, caldav::Client &client, Vec<Problem> &out);
    void pull(const CalP &cal, caldav::Client &client);
    void send(const CalP &cal, const Str &name, caldav::Client &client, Vec<Problem> &out);
};
}
