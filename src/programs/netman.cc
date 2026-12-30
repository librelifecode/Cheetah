/* NetworkManager through nmcli: see netman.h. */
#include "netman.h"

namespace netman {
bool have() { static const bool h = !which("nmcli").empty(); return h; }

Strs split_terse(const Str &line)
{
    Strs out;
    Str cur;
    bool esc = false;
    for (char ch : line) {
        if (esc) { cur += ch; esc = false; }
        else if (ch == '\\') esc = true;
        else if (ch == ':') { out.push_back(cur); cur.clear(); }
        else cur += ch;
    }
    out.push_back(cur);
    return out;
}

Vec<Strs> rows(const Str &out, size_t n)
{
    Vec<Strs> v;
    for (auto &l : lines_of(out)) { Strs p = split_terse(l); if (p.size() >= n) v.push_back(p); }
    return v;
}

void change(const Strs &argv, Ran done, const Str &input)
{
    if (g_getenv("CHEETAH_DRY_RUN") && *g_getenv("CHEETAH_DRY_RUN")) { printf("would run: nmcli %s\n", ::join(" ", argv).c_str()); fflush(stdout); if (done) done(0, "", ""); return; }
    Strs a = { "nmcli" };
    a.insert(a.end(), argv.begin(), argv.end());
    run_async(a, std::move(done), &input);
}

void devices(std::function<void(Vec<Strs>)> done)
{
    run_async({ "nmcli", "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "dev" }, [done](int, Str o, Str) {
        Vec<Strs> v;
        for (auto &p : rows(o, 4)) if (has(Strs{ "wifi", "ethernet", "gsm", "wireguard", "tun", "bridge", "bluetooth" }, p[1])) v.push_back(p);
        done(v);
    });
}

void radio(std::function<void(bool)> done) { run_async({ "nmcli", "radio", "wifi" }, [done](int, Str o, Str) { done(strip(o) == "enabled"); }); }

void networks(std::function<void(Vec<Net>)> done, bool rescan)
{
    run_async({ "nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "dev", "wifi", "list", "--rescan", rescan ? "yes" : "no" }, [done](int, Str out, Str) {
        Vec<Net> best;
        for (auto &p : rows(out, 4)) {
            if (p[1].empty()) continue;
            int sig = atoi(p[2].c_str());
            auto at = std::find_if(best.begin(), best.end(), [&](auto &n) { return n.name == p[1]; });
            Net n{ p[1], p[0] == "*", sig, p[3] };
            if (at == best.end()) best.push_back(n);
            else if (p[0] == "*" || (!at->used && sig > at->signal)) *at = n;
        }
        std::stable_sort(best.begin(), best.end(), [](auto &a, auto &b) { return a.used != b.used ? a.used : a.signal > b.signal; });
        done(best);
    });
}

Str bars(int sig)
{
    static const char *B[] = { "▂", "▄", "▆", "█" };
    Str s;
    for (int i = 0; i < 1 + (sig > 30) + (sig > 55) + (sig > 75); i++) s += B[i];
    return s;
}

void join(GtkWindow *parent, const Str &ssid, const Str &sec, std::function<void(Str)> done)
{
    auto fresh = [ssid, done](const Str &pw) {
        // --ask reads the password from stdin, which keeps it out of the process list
        change({ "--ask", "--wait", "30", "dev", "wifi", "connect", ssid }, [done](int st, Str o, Str e) {
            Str why = cut(strip(e.empty() ? o : e), 0, 200);
            done(st ? (why.empty() ? "It did not answer." : why) : "");
        }, pw.empty() ? "" : pw + "\n");
    };
    Ref<GtkWindow> keep(parent);
    change({ "--wait", "20", "connection", "up", "id", ssid }, [keep, ssid, sec, done, fresh](int st, Str, Str) {
        if (st == 0) done("");
        else if (!sec.empty() && sec != "--") ask_text(keep.p, "The network “" + ssid + "” needs a password.", { .value = "", .ok = "Join", .secret = true, .detail = "" }, fresh);
        else fresh("");
    });
}
}
