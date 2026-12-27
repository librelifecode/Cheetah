#include "procs.h"

#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

static int64_t number(const Strs &v, size_t n)
{
    auto i = n < v.size() ? to_int(v[n]) : std::nullopt;
    if (!i) throw Trouble("not what /proc should say");
    return *i;
}

Total total_time()
{
    Strs v = words_of(partition(read_file("/proc/stat"), "\n").a);
    int64_t sum = 0;
    for (size_t n = 1; n < 9 && n < v.size(); n++) sum += number(v, n);
    return { sum, number(v, 4) + number(v, 5) };
}

Memory mem()
{
    std::map<Str, int64_t> d;
    for (auto &l : lines_of(read_file("/proc/meminfo"))) { Parts p = partition(l, ":"); d[p.a] = number(words_of(p.b), 0) * 1024; }
    auto get = [&](const char *k, int64_t otherwise) { auto i = d.find(k); return i == d.end() ? otherwise : i->second; };
    int64_t total = get("MemTotal", 0), swap = get("SwapTotal", 0);
    return { total, total - get("MemAvailable", get("MemFree", 0)), swap, swap - get("SwapFree", 0) };
}

Proc::Proc(int p, const Proc *was) : pid(p)
{
    static std::map<unsigned, Str> names;
    static const long PAGE = sysconf(_SC_PAGE_SIZE);
    const Str base = fmt("/proc/%d/", pid), s = read_file(base + "stat");
    size_t a = s.find('('), b = s.rfind(')');
    if (a == Str::npos || b == Str::npos || b < a || !g_utf8_validate(s.data(), s.size(), nullptr)) throw Trouble("not what /proc should say");
    const Strs r = words_of(View(s).substr(std::min(b + 2, s.size())));
    name = comm = s.substr(a + 1, b - a - 1); ppid = number(r, 1); state = r[0];
    ticks = number(r, 11) + number(r, 12); nice = number(r, 16); threads = number(r, 17); start = number(r, 19); rss = std::max<int64_t>(0, number(r, 21)) * PAGE;
    if (was && was->start == start && was->comm == comm && was->seen % 8) { uid = was->uid; user = was->user; cmd = was->cmd; name = was->name; seen = was->seen + 1; return; }
    seen = was && was->start == start ? was->seen + 1 : 0;
    struct stat st;
    if (stat(base.c_str(), &st)) os_error(errno);
    uid = st.st_uid;
    auto [i, fresh] = names.try_emplace(uid);
    if (fresh) { passwd *pw = getpwuid(uid); i->second = pw ? pw->pw_name : std::to_string(uid); }
    user = i->second;
    try {
        cmd = read_file(base + "cmdline");
        while (!cmd.empty() && !cmd.back()) cmd.pop_back();
        for (char &c : cmd) if (!c) c = ' ';
        cmd = valid(cmd);
    } catch (const Trouble &) { cmd = ""; }
    if (name == "python3" || name == "sh" || name == "bash" || name == "perl" || length(name) >= 15) {       // the kernel cuts names at 15 letters
        static const Re module("-m cheetah\\.(?:apps\\.)?([\\w.]+)");
        Match m = module.search(cmd);
        Str first = base_name(partition(cmd, " ").a);
        if (m) name = "cheetah-" + swap_all(swap_all(m[1], ".main", ""), ".", "-");
        else if (g_str_has_prefix(first.c_str(), cut(name, 0, 15).c_str())) name = first;
    }
}
