/* Reading what is on a disk, and laying it out as rings, boxes and bubbles. */
#include "diskscan.h"

#include <cerrno>
#include <cmath>
#include <dirent.h>
#include <fcntl.h>
#include <queue>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace disk {

const char *const KIND_NAMES[KINDS] = { "Pictures", "Videos", "Music", "Documents", "Archives and disk images", "Programs and code", "Everything else" };

Kind kind_of(View name)
{
    static const std::map<Str, Kind> ENDINGS = [] {
        std::map<Str, Kind> m;
        for (auto &[k, list] : std::initializer_list<std::pair<Kind, const char *>>{
                 { PICTURES, "jpg jpeg png gif bmp tif tiff webp svg xpm ico heic heif avif jxl raw cr2 cr3 nef arw dng orf rw2 psd xcf kra" },
                 { VIDEOS, "mp4 m4v mkv webm mov avi wmv flv mpg mpeg ogv 3gp ts m2ts vob" },
                 { MUSIC, "mp3 m4a aac flac ogg oga opus wav wma aiff aif mid midi" },
                 { DOCUMENTS, "pdf doc docx odt rtf txt md tex xls xlsx ods csv ppt pptx odp epub mobi djvu html htm" },
                 { ARCHIVES, "zip tar gz tgz bz2 tbz xz txz zst 7z rar cab iso img dmg qcow2 vdi vmdk vhd vhdx deb rpm appimage flatpak snap jar apk" },
                 { PROGRAMS, "so o a ko bin exe dll py pyc js mjs c h cc cpp hpp rs go java class rb php sh pl lua ttf otf woff woff2 pak wasm" } })
            for (auto &e : words_of(list)) m[e] = k;
        return m;
    }();
    size_t dot = name.rfind('.');
    if (dot == View::npos || dot == 0) return OTHER;
    Str end(name.substr(dot + 1));
    for (auto &c : end) if (c >= 'A' && c <= 'Z') c += 32;
    auto i = ENDINGS.find(end);
    if (i != ENDINGS.end()) return i->second;
    return name.find(".so.") != View::npos ? PROGRAMS : OTHER;
}

Str Node::path() const { return parent ? path_join(parent->path(), name) : name; }
int Node::depth() const { int d = 0; for (auto *n = parent; n; n = n->parent) d++; return d; }
bool Node::inside(const Node *of) const { for (auto *n = this; n; n = n->parent) if (n == of) return true; return false; }

/* ---- reading ---- */
static bool made_up(int fd)                 // /proc and /sys say sizes that are on no disk
{
    struct statfs f;
    return !fstatfs(fd, &f) && (f.f_type == 0x9fa0 || f.f_type == 0x62656572);
}

static void order(Node &n)
{
    std::sort(n.kids.begin(), n.kids.end(), [](auto &a, auto &b) { return a->size != b->size ? a->size > b->size : a->name < b->name; });
}

struct Reading {
    Progress &p;
    bool other_disks;
    dev_t dev;
    std::set<std::pair<dev_t, ino_t>> seen;             // files with more than one name
    uint64_t looked = 0;

    void read(Node &n, const Str &path, int depth)
    {
        if (p.stop) return;
        int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        DIR *d = fd < 0 ? nullptr : fdopendir(fd);
        if (!d) { if (fd >= 0) close(fd); n.unread = true; p.unread++; return; }
        if (made_up(fd)) { n.other_disk = true; closedir(d); return; }
        p.now(path);
        Vec<std::pair<Node *, Str>> folders;
        while (struct dirent *e = readdir(d)) {
            const char *name = e->d_name;
            if (p.stop) break;
            if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))) continue;
            struct stat s;
            if (fstatat(fd, name, &s, AT_SYMLINK_NOFOLLOW)) continue;
            auto k = std::make_unique<Node>();
            k->name = name; k->parent = &n; k->dir = S_ISDIR(s.st_mode);
            k->size = (uint64_t)s.st_blocks * 512;
            if (k->dir) {
                if (s.st_dev != dev && !other_disks) { k->other_disk = true; k->size = 0; }
                else folders.emplace_back(k.get(), path_join(path, k->name));
            } else {
                if (s.st_nlink > 1 && !seen.emplace(s.st_dev, s.st_ino).second) k->size = 0;
                k->kind = kind_of(k->name); k->files = 1;
                p.files++;
            }
            p.bytes += k->size;
            n.kids.push_back(std::move(k));
        }
        closedir(d);
        for (auto &[k, where] : folders) {
            if (depth < 400) read(*k, where, depth + 1);
            else k->unread = true;
        }
        uint64_t of[KINDS] = {};
        for (auto &k : n.kids) { n.size += k->size; n.files += k->files; of[k->kind] += k->size; }
        n.kind = (Kind)(std::max_element(of, of + KINDS) - of);
        if (!of[n.kind]) n.kind = OTHER;
        order(n);
    }
};

std::unique_ptr<Node> scan(const Str &path, Progress &p, bool other_disks)
{
    struct stat s;
    if (stat(path.c_str(), &s) || !S_ISDIR(s.st_mode)) return nullptr;
    auto top = std::make_unique<Node>();
    top->name = real_path(path); top->dir = true; top->size = (uint64_t)s.st_blocks * 512;
    Reading r{ p, other_disks, s.st_dev, {}, 0 };
    r.read(*top, top->name, 0);
    if (p.stop) return nullptr;
    return top;
}

void take_out(Node *n)
{
    Node *up = n->parent;
    if (!up) return;
    uint64_t size = n->size, files = n->files;
    auto &v = up->kids;
    v.erase(std::find_if(v.begin(), v.end(), [n](auto &k) { return k.get() == n; }));
    for (; up; up = up->parent) { up->size -= size; up->files -= files; if (up->parent) order(*up->parent); }
}

template <class F> static void each_file(const Node *n, F &&f)
{
    for (auto &k : n->kids) if (k->dir) each_file(k.get(), f); else f(k.get());
}

Vec<Node *> largest_files(Node *top, size_t most)
{
    auto more = [](Node *a, Node *b) { return a->size > b->size; };
    std::priority_queue<Node *, Vec<Node *>, decltype(more)> q(more);
    each_file(top, [&](Node *f) {
        if (!f->size) return;
        if (q.size() < most) q.push(f);
        else if (f->size > q.top()->size) { q.pop(); q.push(f); }
    });
    Vec<Node *> v;
    for (; !q.empty(); q.pop()) v.push_back(q.top());
    std::reverse(v.begin(), v.end());
    return v;
}

std::array<std::pair<uint64_t, uint64_t>, KINDS> by_kind(const Node *top)
{
    std::array<std::pair<uint64_t, uint64_t>, KINDS> v{};
    each_file(top, [&](const Node *f) { v[f->kind].first += f->size; v[f->kind].second++; });
    return v;
}

/* ---- rings ---- */
bool Shape::hit(double px, double py) const
{
    if (form == BOX) return px >= x && py >= y && px < x + w && py < y + h;
    double dx = px - x, dy = py - y, r = std::hypot(dx, dy);
    if (form == CIRCLE) return r <= outer;
    if (r < inner || r >= outer) return false;
    double a = std::atan2(dx, -dy);
    if (a < 0) a += 2 * M_PI;
    return a >= from && a < to;
}

static void ring(Shapes &out, Node *n, double cx, double cy, double hole, double band, double from, double to, int level, int levels)
{
    if (level >= levels || !n->size) return;
    const double LEAST = .012;                          // radians
    double a = from, rest = 0;
    for (auto &k : n->kids) {
        double span = (to - from) * ((double)k->size / n->size);
        if (span < LEAST) { rest += span; continue; }
        double inner = hole + level * band, outer = inner + band;
        out.push_back({ k.get(), level, cx, cy, 0, 0, a, a + span, inner, outer, (a + span / 2) / (2 * M_PI), Shape::ARC });
        if (k->dir) ring(out, k.get(), cx, cy, hole, band, a, a + span, level + 1, levels);
        a += span;
    }
    if (rest >= LEAST) out.push_back({ nullptr, level, cx, cy, 0, 0, a, a + rest, hole + level * band, hole + (level + 1) * band, (a + rest / 2) / (2 * M_PI), Shape::ARC });
}

static int deep(const Node *n, int most)
{
    int d = 0;
    if (most) for (auto &k : n->kids) { d = std::max(d, 1 + deep(k.get(), most - 1)); if (d == most) break; }
    return d;
}

Shapes rings(Node *top, double cx, double cy, double radius, int levels)
{
    Shapes out;
    double hole = radius * .28;
    ring(out, top, cx, cy, hole, (radius - hole) / std::max(2, deep(top, levels)), 0, 2 * M_PI, 0, levels);
    return out;
}

/* ---- boxes: as squarish as they can be made ---- */
static double worst(const Vec<double> &row, double sum, double side)
{
    double t = sum / side, bad = 0;
    for (double a : row) { double len = a / t; bad = std::max(bad, std::max(len / t, t / len)); }
    return bad;
}

static void squares(Shapes &out, Node *n, double x, double y, double w, double h, double turn, double share, int level, int levels)
{
    if (level >= levels || w < 4 || h < 4 || !n->size) return;
    struct Piece { Node *node; double area; };
    Vec<Piece> all;
    double scale = w * h / n->size, rest = 0;
    for (auto &k : n->kids) { double a = k->size * scale; if (a < 30) rest += a; else all.push_back({ k.get(), a }); }
    if (rest >= 30) all.push_back({ nullptr, rest });
    double done = 0, whole = w * h;
    for (size_t i = 0; i < all.size() && w > .5 && h > .5;) {
        double side = std::min(w, h), sum = 0, best = 1e300;
        Vec<double> row;
        size_t j = i;
        for (; j < all.size(); j++) {
            row.push_back(all[j].area);
            double now = worst(row, sum + all[j].area, side);
            if (now > best) break;
            best = now; sum += all[j].area;
        }
        double thick = sum / side, at = 0;
        bool column = w >= h;                               // the row stands at the left, else it lies on top
        for (; i < j; i++) {
            double len = all[i].area / thick;
            double bx = column ? x : x + at, by = column ? y + at : y, bw = column ? thick : len, bh = column ? len : thick;
            at += len;
            double s = share * all[i].area / whole, mine = turn + share * done / whole;
            done += all[i].area;
            Node *k = all[i].node;
            out.push_back({ k, level, bx, by, bw, bh, 0, 0, 0, 0, mine + s / 2, Shape::BOX });
            if (k && k->dir && bw > 26 && bh > 30) {
                double head = bh > 44 && bw > 50 ? 15 : 3;
                squares(out, k, bx + 3, by + head, bw - 6, bh - head - 3, mine, s, level + 1, levels);
            }
        }
        if (column) { x += thick; w -= thick; } else { y += thick; h -= thick; }
    }
}

Shapes boxes(Node *top, double x, double y, double w, double h, int levels)
{
    Shapes out;
    squares(out, top, x, y, w, h, 0, 1, 0, levels);
    return out;
}

/* ---- bubbles ---- */
struct Circle { double x, y, r; };

/* Circles of these radii, the largest first, close to the middle and not over one another: each
 * takes the free place nearest the middle that touches two of those before it. */
static Vec<Circle> pack(const Vec<double> &radii)
{
    Vec<Circle> v;
    auto free_at = [&](double x, double y, double r) {
        for (auto &c : v) if (std::hypot(c.x - x, c.y - y) < c.r + r - 1e-7) return false;
        return true;
    };
    for (double r : radii) {
        if (v.empty()) { v.push_back({ 0, 0, r }); continue; }
        if (v.size() == 1) { v.push_back({ v[0].r + r, 0, r }); continue; }
        double bx = 0, by = 0, best = 1e300;
        for (size_t i = 0; i < v.size(); i++)
            for (size_t j = i + 1; j < v.size(); j++) {
                double a = v[i].r + r, b = v[j].r + r, dx = v[j].x - v[i].x, dy = v[j].y - v[i].y, d = std::hypot(dx, dy);
                if (d > a + b || d < std::fabs(a - b) || d == 0) continue;
                double l = (a * a - b * b + d * d) / (2 * d), h = std::sqrt(std::max(0., a * a - l * l));
                for (double side : { 1., -1. }) {
                    double x = v[i].x + (l * dx - side * h * dy) / d, y = v[i].y + (l * dy + side * h * dx) / d, far = x * x + y * y;
                    if (far < best && free_at(x, y, r)) { best = far; bx = x; by = y; }
                }
            }
        if (best == 1e300) { double right = 0; for (auto &c : v) right = std::max(right, c.x + c.r); bx = right + r; by = 0; }
        v.push_back({ bx, by, r });
    }
    return v;
}

static void blow(Shapes &out, Node *n, double cx, double cy, double radius, double turn, double share, int level)
{
    if (!n->size) return;
    const size_t MOST = level ? 24 : 60;
    Vec<Node *> nodes;
    Vec<double> radii;
    uint64_t rest = 0;
    for (auto &k : n->kids) {
        if (nodes.size() < MOST && k->size * 600 >= n->size) { nodes.push_back(k.get()); radii.push_back(std::sqrt((double)k->size / n->size)); }
        else rest += k->size;
    }
    if (rest * 600 >= n->size) {
        double r = std::sqrt((double)rest / n->size);
        size_t at = std::upper_bound(radii.begin(), radii.end(), r, std::greater<double>()) - radii.begin();
        radii.insert(radii.begin() + at, r); nodes.insert(nodes.begin() + at, nullptr);
    }
    if (nodes.empty()) return;
    Vec<Circle> c = pack(radii);
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (auto &q : c) { x0 = std::min(x0, q.x - q.r); x1 = std::max(x1, q.x + q.r); y0 = std::min(y0, q.y - q.r); y1 = std::max(y1, q.y + q.r); }
    double mx = (x0 + x1) / 2, my = (y0 + y1) / 2, far = 0;
    for (auto &q : c) far = std::max(far, std::hypot(q.x - mx, q.y - my) + q.r);
    double k = radius / far, angle = 0;
    for (size_t i = 0; i < c.size(); i++) {
        double x = cx + (c[i].x - mx) * k, y = cy + (c[i].y - my) * k, r = c[i].r * k;
        double s = share * radii[i] * radii[i], mine = turn + share * angle;
        angle += radii[i] * radii[i];
        out.push_back({ nodes[i], level, x, y, 0, 0, 0, 0, 0, std::max(0., r - 1), mine + s / 2, Shape::CIRCLE });
        if (!level && nodes[i] && nodes[i]->dir && r > 22) blow(out, nodes[i], x, y, r * .86, mine, s, 1);
    }
}

Shapes bubbles(Node *top, double cx, double cy, double radius)
{
    Shapes out;
    blow(out, top, cx, cy, radius, 0, 1, 0);
    return out;
}

}
