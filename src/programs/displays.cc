/* Monitors, through xrandr: see displays.h. */
#include "displays.h"
#include "ui.h"

namespace displays {
const Vec<int> SIZES = { 50, 67, 75, 80, 90, 100, 110, 125, 133, 150, 175, 200, 225, 250, 300 };
static const int FINE = 110;                        // dots per inch an ordinary monitor stays below

const Vec<double> *Output::rates(const Str &m) const { for (auto &x : modes) if (x.first == m) return &x.second; return nullptr; }
double Output::fastest(const Str &m) const { auto *r = rates(m); return r && !r->empty() ? *std::max_element(r->begin(), r->end()) : 0; }

Str Output::title() const
{
    Str b;
    for (size_t i = 0; i + 1 < edid.size(); i += 2) {
        auto v = to_int(View(edid).substr(i, 2), 16);
        if (!v) { b.clear(); break; }
        b += (char)*v;
    }
    size_t i = b.find(Str("\0\0\0\xfc\0", 5));
    if (i != Str::npos) {
        Str t = b.size() > i + 5 ? b.substr(i + 5, 13) : "";
        t = strip(valid(t.substr(0, t.find('\n'))));
        return t.empty() ? name : t;
    }
    return name.starts_with("eDP") || name.starts_with("LVDS") || name.starts_with("DSI") ? "Built-in Display" : name;
}

std::pair<int, int> Output::dots() const
{
    static const Re re("(\\d+)x(\\d+)");
    Match m = re.match(mode);
    if (!m) return { 0, 0 };
    int a = atoi(m[1].c_str()), b = atoi(m[2].c_str());
    return rotation == "left" || rotation == "right" ? std::pair{ b, a } : std::pair{ a, b };
}

std::pair<int, int> Output::size() const
{
    auto [a, b] = dots();
    return { (int)std::ceil(a * 100. / zoom - 1e-6), (int)std::ceil(b * 100. / zoom - 1e-6) };
}

int Output::suggested() const
{
    auto d = dots();
    int wide = std::max(d.first, d.second);
    if (mm < 100 || !wide) return 100;              // a projector or television, or one that does not say
    double dpi = wide * 25.4 / mm;
    if (dpi <= FINE) return 100;
    int best = 100;
    for (int z : SIZES) if (z >= 100 && z <= 200 && std::abs(z - dpi / 96 * 100) < std::abs(best - dpi / 96 * 100)) best = z;
    return best;
}

Outputs parse(const Str &text)
{
    static const Re head("(\\S+) (connected|disconnected|unknown connection)( primary)?(?: (\\d+)x(\\d+)\\+(-?\\d+)\\+(-?\\d+))?(?: (left|right|inverted|normal))?(?: [xXyY] (?:and [yY] )?axis)*(.*)"),
        phys("(\\d+)mm x (\\d+)mm"), property("\\t\\S"), edid("\\s+[0-9a-f]{32}\\s*$"), line("   (\\d+x\\d+\\S*)\\s+(.*)"), rates("(\\d+(?:\\.\\d+)?)(\\*?)(?: ?)(\\+?)");
    Outputs outs;
    Str prop;
    for (auto &l : lines_of(text)) {
        if (Match m = head.match(l)) {
            outs.emplace_back(); prop.clear();
            Output &c = outs.back();
            c.name = m[1]; c.connected = m[2] != "disconnected"; c.primary = m.took(3);
            if (m.took(4)) { c.on = true; c.w = atoi(m[4].c_str()); c.h = atoi(m[5].c_str()); c.x = atoi(m[6].c_str()); c.y = atoi(m[7].c_str()); c.rotation = m.took(8) ? m[8] : "normal"; }
            if (Match mm = phys.search(l)) c.mm = atoi(mm[1].c_str());
            continue;
        }
        if (outs.empty()) continue;
        Output &c = outs.back();
        if (property.match(l)) { prop = split(strip(l), ":")[0]; continue; }
        if (prop == "EDID" && edid.match(l)) { c.edid += strip(l); continue; }
        if (Match m = line.match(l)) {
            prop.clear();
            for (Match &r : rates.all(m[2])) {
                double rate = to_real(r[1]).value_or(0);
                auto at = std::find_if(c.modes.begin(), c.modes.end(), [&](auto &x) { return x.first == m[1]; });
                if (at == c.modes.end()) at = c.modes.insert(c.modes.end(), { m[1], {} });
                if (std::find(at->second.begin(), at->second.end(), rate) == at->second.end()) at->second.push_back(rate);
                if (!r[2].empty()) { c.mode = m[1]; c.rate = rate; }
                if (!r[3].empty() && c.best.empty()) c.best = m[1];
            }
        }
    }
    for (auto &o : outs) {
        if (o.best.empty() && !o.modes.empty()) o.best = o.modes[0].first;
        int dots = o.dots().first;
        if (o.on && o.w && dots && std::abs(dots - o.w) > 1) {
            double z = dots * 100. / o.w;
            int near = SIZES[0];
            for (int s : SIZES) if (std::abs(s - z) < std::abs(near - z)) near = s;
            o.zoomed = true; o.zoom = std::abs(near - z) < 1.5 ? near : std::max(25, (int)nearest(z));
        }
    }
    return outs;
}

Outputs read()
{
    Ran r = run_wait({ "xrandr", "--props" }, 10);
    return r.started && !r.late ? parse(valid(r.out)) : Outputs();
}

Str signature(const Outputs &outs)
{
    Strs v;
    for (auto &o : outs) if (o.connected) v.push_back(o.name + ":" + (o.edid.size() > 16 ? o.edid.substr(16, 20) : ""));
    std::sort(v.begin(), v.end());
    return "set-" + take(g_compute_checksum_for_string(G_CHECKSUM_SHA1, join("|", v).c_str(), -1)).substr(0, 12);
}

/* Drivers that cannot stretch a picture refuse even to be asked, so say nothing while there is no need. */
static Strs stretch(const Output &o)
{
    if (o.zoom == 100) return o.zoomed ? Strs{ "--scale", "1x1" } : Strs{};
    Str k = fmt("%.6g", 100. / o.zoom);
    return { "--scale", k + "x" + k, "--filter", o.zoom % 100 == 0 ? "nearest" : "bilinear" };
}

Strs plan(const Outputs &outs)
{
    Strs a = { "xrandr" };
    auto add = [&a](const Strs &v) { a.insert(a.end(), v.begin(), v.end()); };
    for (auto &o : outs) {
        if (!o.on || !o.connected || o.mode.empty()) {
            if (o.on || o.connected || o.w) add({ "--output", o.name, "--off" });
            continue;
        }
        add({ "--output", o.name, "--mode", o.mode });
        if (o.rate) add({ "--rate", fmt("%.2f", o.rate) });
        add({ "--pos", fmt("%dx%d", o.x, o.y), "--rotate", o.rotation });
        add(stretch(o));
        if (o.primary) a.push_back("--primary");
    }
    return a;
}

/* The same displays, side by side, with everything at its normal size: any driver can do that. */
static void unstretched(Outputs &outs)
{
    int x = 0;
    for (auto &o : outs) { o.zoom = 100; o.zoomed = false; if (o.on) { o.x = x; o.y = 0; x += o.size().first; } }
}

void tidy(Outputs &outs)
{
    int x = INT32_MAX, y = INT32_MAX;
    Output *first = nullptr;
    bool main = false;
    for (auto &o : outs) if (o.on) { if (!first) first = &o; x = std::min(x, o.x); y = std::min(y, o.y); main |= o.primary; }
    if (!first) return;
    for (auto &o : outs) if (o.on) { o.x -= x; o.y -= y; }
    if (!main) first->primary = true;
}

void save(const Outputs &outs)
{
    Vec<Json> rows;
    for (auto &o : outs) if (o.connected)
        rows.push_back(Json::object({ { "name", o.name }, { "on", o.on }, { "x", o.x }, { "y", o.y }, { "mode", o.mode }, { "rate", o.rate }, { "rotation", o.rotation }, { "primary", o.primary }, { "zoom", o.zoom } }));
    conf.set("displays", signature(outs).c_str(), Json::array(rows).dump());
}

/* The arrangement kept for these monitors, if every mode still exists. */
static std::optional<Outputs> saved(Outputs outs)
{
    Json rows;
    try { rows = Json::parse(conf.text("displays", signature(outs).c_str(), "[]")); } catch (const Trouble &) { return std::nullopt; }
    std::map<Str, Output *> by;
    for (auto &o : outs) if (o.connected) by[o.name] = &o;
    bool any = false;
    for (auto &r : rows.list) {
        auto i = by.find(r["name"].text());
        if (i == by.end() || (r["on"].truth() && !i->second->rates(r["mode"].text()))) return std::nullopt;
        any |= r["on"].truth();
    }
    if (!any) return std::nullopt;
    for (auto &o : outs) { o.on = false; o.zoom = 100; }
    for (auto &r : rows.list) {
        Output &o = *by[r["name"].text()];
        o.on = r["on"].truth(); o.x = (int)r["x"].whole(); o.y = (int)r["y"].whole(); o.mode = r["mode"].text(); o.rate = r["rate"].real(); o.rotation = r["rotation"].text("normal"); o.primary = r["primary"].truth();
        if (r.has("zoom")) o.zoom = (int)r["zoom"].whole(100);
    }
    return outs;
}

/* Something sensible when a monitor was plugged in or pulled out.  Nothing when nothing has to change. */
static std::optional<Outputs> arrange(Outputs outs)
{
    bool change = true;
    for (auto &o : outs) { if (o.on && !o.connected) change = false; if (o.connected && !o.on && !o.modes.empty()) change = false; }
    bool lit = std::any_of(outs.begin(), outs.end(), [](auto &o) { return o.on; });
    if (change && lit) return std::nullopt;
    for (auto &o : outs) if (!o.connected) o.on = false;
    int x = 0;
    for (auto &o : outs) if (o.on) x = std::max(x, o.x + o.size().first);
    for (auto &o : outs) if (o.connected && !o.on && !o.modes.empty()) { o.on = true; o.mode = o.best; o.rate = o.fastest(o.best); o.rotation = "normal"; o.x = x; o.y = 0; x += o.size().first; }
    tidy(outs);
    return outs;
}

bool restore(bool hotplug)
{
    Outputs outs = read();
    Strs before = plan(outs);
    if (outs.empty()) return false;
    auto now = saved(outs);
    if (!now && hotplug) now = arrange(read());
    if (!now) return false;
    Strs after = plan(*now);
    if (after == before) return false;
    Ran r = run_wait(after, 20);
    if (r.status && std::any_of(now->begin(), now->end(), [](auto &o) { return o.zoom != 100; })) { unstretched(*now); run_wait(plan(*now), 20); }       // a refusal can leave a display dark
    return true;
}
}
