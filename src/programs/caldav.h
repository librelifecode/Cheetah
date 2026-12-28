/* A CalDAV client (RFC 4791), as cheetah/caldav.py.  Everything here waits for the network, so call it from a thread,
 * and use a client only on the thread that made it.  The password only goes to the server it was given for, or to another
 * machine of the same domain that this one names over an encrypted connection. */
#pragma once
#include "base.h"

typedef struct _SoupSession SoupSession;

namespace caldav {
struct Failure : Trouble {                                  // something to tell the user; code is the HTTP status, 0 if there was no answer
    enum Kind { OTHER, DENIED, CHANGED, GONE } kind = OTHER;
    Failure(const Str &m, int code = 0, Kind k = OTHER) : Trouble(m, code), kind(k) {}
};

Str tidy(const Str &url);                                   // what a person types as an address of a server, made whole
struct Url { Str scheme, netloc, host, path, query; int port = 0; };
Url split_url(const Str &url);
bool is_local(const Str &host);

struct Found { Str url, name, color, tag; bool readonly = false; };
struct Fetched { Str url, etag, text; };

struct Client {
    Str base, user, password;
    Client(const Str &url, const Str &user = "", const Str &password = "", double timeout = 25);
    ~Client();
    Client(const Client &) = delete;
    Vec<Found> calendars();
    Vec<std::pair<Str, Str>> tags(const Str &url);          // the address and etag of each event of a calendar
    Vec<Fetched> fetch(const Str &url, const Strs &wanted);
    Str put(const Str &url, const Str &text, const std::optional<Str> &etag);       // etag: the version it replaces, none for a new one
    void del(const Str &url, const Str &etag);
    std::optional<std::pair<Str, Str>> download(const Str &tag = "");               // (text, tag), or nothing if it has not changed
    bool trusted(const Str &url) const;                     // whether the password may go there
private:
    struct Reply { int status = 0; Str data, at; std::map<Str, Str> headers; Strs offers; Str reason; };
    SoupSession *session = nullptr;
    Str scheme;                                             // basic or digest, as the server asked
    std::map<Str, Str> nonce;
    int count = 0;
    bool unreachable = false;
    Reply once(const Str &method, const Str &url, const Str *body, const std::map<Str, Str> &headers);
    Str sign(const Str &method, const Str &url);
    bool challenge(const Reply &r);
    Reply ask(const Str &method, const Str &url, const Str *body = nullptr, const std::map<Str, Str> &headers = {}, bool unchanged_ok = false);
    struct Row;
    Vec<Row> dav(const Str &method, const Str &url, const Str &body, int depth = 0);
    Strs principal();
};
}
