/* Icon themes from GitHub: addresses, hostile archives, and making a theme of one.  As tests/test_iconthemes.py. No network is used. */
#include "check.h"
#include "../../src/programs/iconthemes.h"

#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
using namespace iconthemes;

/* ---- files to put in an archive ---- */
static Str be(uint32_t v) { return { (char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v }; }
static Str le(uint32_t v) { return { (char)v, (char)(v >> 8), (char)(v >> 16), (char)(v >> 24) }; }
static Str le2(uint32_t v) { return { (char)v, (char)(v >> 8) }; }
struct Colour { int r = 40, g = 90, b = 220; };
static Str png(int w = 16, int h = 16, Colour c = {})
{
    auto chunk = [](const Str &k, const Str &d) { Str t = k + d; return be(d.size()) + t + be(crc32(0, (const Bytef *)t.data(), t.size())); };
    Str rows;
    if ((int64_t)w * h < 1 << 20) for (int y = 0; y < h; y++) { rows += '\0'; for (int x = 0; x < w; x++) rows += Str{ (char)c.r, (char)c.g, (char)c.b, (char)255 }; }
    uLongf n = compressBound(rows.size());
    Str z(n, '\0');
    compress((Bytef *)z.data(), &n, (const Bytef *)rows.data(), rows.size()); z.resize(n);
    return Str("\x89PNG\r\n\x1a\n", 8) + chunk("IHDR", be(w) + be(h) + Str("\10\6\0\0\0", 5)) + chunk("IDAT", z) + chunk("IEND", "");
}
struct Dir { Str path; int size; Str type, context; };
static Str index(const Vec<Dir> &dirs, const Str &name = "Test", const Str &extra = "")
{
    Strs all;
    for (auto &d : dirs) all.push_back(d.path);
    Str t = fmt("[Icon Theme]\nName=%s\n%sDirectories=%s\n", name, extra, join(",", all));
    for (auto &d : dirs) t += fmt("[%s]\nSize=%d\nType=%s\nContext=%s\n", d.path, d.size, d.type, d.context);
    return t;
}
static const Dir BIG{ "128x128/apps", 128, "Fixed", "Applications" }, SMALL{ "16x16/places", 16, "Fixed", "Places" };

struct Thing { Str name, data; char type = '0'; };                      // of type 2 it is a link to data
static Thing to(const Str &name, const Str &target) { return { name, target, '2' }; }
static Str archive(const Vec<Thing> &things)
{
    Str t;
    for (auto &x : things) {
        bool file = x.type == '0';
        Str h(512, '\0');
        h.replace(0, x.name.size(), x.name); h.replace(100, 7, "0000644"); h.replace(108, 7, "0000000"); h.replace(116, 7, "0000000");
        h.replace(124, 11, fmt("%011o", file ? (int64_t)x.data.size() : 0)); h.replace(136, 11, "00000000000"); h.replace(148, 8, "        ");
        h[156] = x.type; if (!file) h.replace(157, x.data.size(), x.data);
        h.replace(257, 8, Str("ustar\0" "00", 8));
        int sum = 0;
        for (unsigned char c : h) sum += c;
        h.replace(148, 7, fmt("%06o", sum) + Str(1, '\0'));
        t += h;
        if (file) { t += x.data; t.append((512 - x.data.size() % 512) % 512, '\0'); }
    }
    t.append(1024, '\0');
    z_stream z{};
    deflateInit2(&z, 9, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY);
    Str out(deflateBound(&z, t.size()), '\0');
    z.next_in = (Bytef *)t.data(); z.avail_in = t.size(); z.next_out = (Bytef *)out.data(); z.avail_out = out.size();
    deflate(&z, Z_FINISH); out.resize(z.total_out); deflateEnd(&z);
    return out;
}

/* ---- a place for the themes ---- */
struct Fetched {
    Str dir = temp_dir("cheetah-test-"), stores = path_join(dir, "stores"), icons = path_join(dir, "icons");
    Fetched() { homes_hook = { stores, icons }; }
    ~Fetched() { homes_hook.reset(); fetch_hook = nullptr; browser_icon_hook = nullptr; own_names_hook = nullptr; remove_tree(dir); }
    Strs unpacked(const Vec<Thing> &things)
    {
        Str a = path_join(dir, "a.tar.gz"), root = path_join(dir, "root");
        write_file(a, archive(things)); mkdir(root.c_str(), 0777); unpack(a, root);
        return tree(root);
    }
    static Strs tree(const Str &root)
    {
        Strs out;
        walk(root, [&](const Str &d, Strs &dirs, const Strs &files) { for (auto &f : files) out.push_back(rel_path(path_join(d, f), root)); for (auto &f : dirs) if (is_link(path_join(d, f))) out.push_back(rel_path(path_join(d, f), root)); });
        std::sort(out.begin(), out.end());
        return out;
    }
    Str put(const Str &data, const Str &address = "https://github.com/Some-One/Theme")
    {
        fetch_hook = [data](int f) { if (write(f, data.data(), data.size()) < 0) os_error(errno); };
        return install(address);
    }
    Str put(const Vec<Thing> &things, const Str &address = "https://github.com/Some-One/Theme") { return put(archive(things), address); }
    Str text(const Str &i, const Str &rest = "index.theme") { return read_file(path_join(icons, i, rest)); }
    std::map<Str, Str> links(const Str &i, const Str &folder)
    {
        std::map<Str, Str> out;
        for (auto &f : list_dir(path_join(icons, i, folder))) out[f] = base_name(real_path(path_join(icons, i, folder, f)));
        return out;
    }
    std::map<Str, Str> names(const Str &i)
    {
        std::map<Str, Str> out;
        for (auto &f : list_dir(path_join(icons, i, "cheetah-names"))) { char b[4096]; ssize_t n = readlink(path_join(icons, i, "cheetah-names", f).c_str(), b, sizeof b); out[f] = base_name(Str(b, MAX(n, 0))); }
        return out;
    }
};
static Strs list(const Str &p) { Strs v = list_dir(p); std::sort(v.begin(), v.end()); return v; }
static bool refused(const std::function<void()> &f) { try { f(); return false; } catch (const Sentence &) { return true; } }
using Map = std::map<Str, Str>;

/* ---- addresses ---- */
TEST(good_addresses)
{
    for (auto *a : { "https://github.com/o/n", "github.com/o/n/", " https://www.github.com/o/n.git ", "http://github.com/o/n?tab=readme#x" }) { Address x = parse(a); CHECK(x.owner == "o" && x.name == "n" && !x.ref && x.folder.empty()); }
    Address x = parse("https://github.com/o/n/tree/main/a/b%20c");
    CHECK(x.owner == "o" && x.name == "n" && x.ref == "main" && x.folder == "a/b c");
}
TEST(bad_addresses)
{
    for (auto *a : { "", "x", "https://github.com/o", "https://example.com/o/n", "https://github.com.example.com/o/n", "https://github.com@example.com/o/n", "https://me:pw@github.com/o/n",
                     "file:///etc/passwd", "ftp://github.com/o/n", "https://github.com:8443/o/n", "https://github.com/o/..", "https://github.com/o/n/tree/main/../..", "https://github.com/o/n/tree/a%2fb",
                     "https://github.com/o/n/blob/main/x", "https://github.com/%2e%2e/n", "https://[github.com/o/n", "https://github.com/o/n%0d%0aX" })
        if (!refused([&] { parse(a); })) { failures++; std::cout << "taken: " << a << std::endl; }
}
TEST(redirects_stay_on_github)
{
    check_host("https://codeload.github.com/o/n");
    for (auto *u : { "http://codeload.github.com/o/n", "https://example.com/", "https://codeload.github.com.example.com/", "file:///etc/passwd", "https://127.0.0.1/", "https://github.com:22/" })
        if (!refused([&] { check_host(u); })) { failures++; std::cout << "taken: " << u << std::endl; }
}

/* A server of our own that gives one answer after the other. */
struct Server {
    int s, port;
    Strs asked;
    Strs answers;
    std::atomic<bool> over{false};
    explicit Server(Strs a) : answers(std::move(a))
    {
        s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_in at{}; at.sin_family = AF_INET; at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t n = sizeof at;
        if (bind(s, (sockaddr *)&at, n) || listen(s, 5) || getsockname(s, (sockaddr *)&at, &n)) os_error(errno);
        port = ntohs(at.sin_port);
        thread([this] {
            for (auto &x : answers) {
                int c = accept(s, nullptr, nullptr);
                Str q; char b[4096];
                while (!has(q, "\r\n\r\n")) { ssize_t k = read(c, b, sizeof b); if (k <= 0) break; q.append(b, k); }
                asked.push_back(q);
                for (View v = x; !v.empty();) { ssize_t k = send(c, v.data(), v.size(), MSG_NOSIGNAL); if (k <= 0) break; v.remove_prefix(k); }
                close(c);
            }
            over = true;
        });
    }
    ~Server() { shutdown(s, SHUT_RDWR); close(s); for (int i = 0; i < 500 && !over; i++) g_usleep(1000); }
    Str url(const Str &p = "/") { return fmt("http://127.0.0.1:%d%s", port, p); }
};
struct Loaded { Str data, trouble; int64_t told = 0; };
static Loaded load(const Str &url, std::function<void(const Str &)> check = [](const Str &) {}, Stopped stopped = nullptr)
{
    Str p = path_join(TMP, "loaded");
    int f = open(p.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
    Loaded l;
    try { download(url, f, [&](int64_t n) { l.told = n; }, stopped, check); } catch (const Sentence &e) { l.trouble = e.what(); } catch (const Cancelled &) { l.trouble = "cancelled"; }
    close(f); l.data = read_file(p);
    return l;
}
static Str answer(const Str &status, const Str &headers = "", const Str &body = "") { return "HTTP/1.1 " + status + "\r\nConnection: close\r\n" + headers + "\r\n" + body; }
TEST(download)
{
    Str gz = archive({ { "r/a", "x" } });
    { Server s({ answer("200 OK", fmt("Content-Encoding: gzip\r\nContent-Length: %d\r\n", (int64_t)gz.size()), gz) }); Loaded l = load(s.url()); CHECK(l.data == gz); SAME(l.trouble, Str()); SAME(l.told, (int64_t)gz.size()); CHECK(has(s.asked[0], "User-Agent: Cheetah\r\n")); }
    { Server s({ answer("302 Found", "Location: /b\r\n"), answer("200 OK", "", "ok") }); SAME(load(s.url("/a")).data, Str("ok")); CHECK(s.asked[1].starts_with("GET /b ")); }
    { Server s({ answer("404 Not Found") }); SAME(load(s.url()).trouble, Str("GitHub has nothing at that address, or it is private.")); }
    { Server s({ answer("503 Busy") }); SAME(load(s.url()).trouble, Str("GitHub could not send the theme (error 503). Try again later.")); }
    { Server s({ answer("302 Found", "Location: file:///etc/passwd\r\n") }); SAME(load(s.url()).trouble, Str("GitHub could not send the theme (error 302). Try again later.")); }
    { Server s({ answer("302 Found") }); SAME(load(s.url()).trouble, Str("GitHub could not send the theme (error 302). Try again later.")); }
    /* a redirect to somewhere else is not followed, and nothing is asked of GitHub's stand-in at all if the address is wrong */
    int n = 0;
    { Server s({ answer("302 Found", "Location: http://127.0.0.2:1/x\r\n") }); Loaded l = load(s.url(), [&](const Str &u) { n++; if (!has(u, "127.0.0.1")) check_host(u); }); SAME(l.trouble, Str("GitHub sent the download to another address, so it was stopped.")); CHECK(n >= 2); }
    SAME(load("http://127.0.0.1:1/", check_host).trouble, Str("GitHub sent the download to another address, so it was stopped."));
    CHECK(load("http://127.0.0.1:1/").trouble.starts_with("The theme could not be downloaded: "));
    { Strs again(10, answer("302 Found", "Location: /a\r\n")); Server s(again); SAME(load(s.url("/a")).trouble, Str("GitHub could not send the theme (error 302). Try again later.")); SAME((int64_t)s.asked.size(), 5); load(s.url()); }
    { Server s({ answer("200 OK", "Content-Length: 100\r\n", "half") }); Loaded l = load(s.url()); SAME(l.data, Str("half")); SAME(l.trouble, Str()); }
    int64_t most = MAX_DOWNLOAD; MAX_DOWNLOAD = 1 << 20;
    { Server s({ answer("200 OK", "", Str(3 << 20, 'x')) }); SAME(load(s.url()).trouble, Str("The download is larger than 1 MB, so it was stopped.")); }
    MAX_DOWNLOAD = most;
    { Server s({ answer("200 OK", "", "x") }); SAME(load(s.url(), [](const Str &) {}, [] { return true; }).trouble, Str("cancelled")); }
}

/* ---- archives ---- */
TEST(only_pictures)
{
    Fetched t;
    Str amps;
    for (int i = 0; i < 2001; i++) amps += "&a;";
    SAME(t.unpacked({ { "r/index.theme", "x" }, { "r/a.png", png() }, { "r/a.svg", "<svg/>" }, { "r/install.sh", "#!/bin/sh" }, { "r/fake.png", "#!/bin/sh" }, { "r/fake.svg", "no" },
                      { "r/huge.png", png(50000, 50000) }, { "r/bomb.svg", "<!DOCTYPE x [<!ENTITY a \"bb\"><!ENTITY b \"&a;&a;\">]><svg/>" }, { "r/file.svg", "<!DOCTYPE x [<!ENTITY a SYSTEM \"file:///etc/passwd\">]><svg/>" },
                      { "r/many.svg", "<!DOCTYPE x [<!ENTITY a \"" + Str(300, 'b') + "\">]><svg>" + amps + "</svg>" }, { "r/.git/a.png", png() }, { "r/x.xpm", "x" }, { "r/fat.svg", "<svg/>" + Str(MAX_PICTURE, ' ') },
                      { "r/dev.png", "", '3' }, { "r/fifo.png", "", '6' }, { "r/hard.png", "/etc/passwd", '1' } }), Strs{ "a.png", "a.svg", "index.theme" });
}
TEST(addresses_drawing_programs_define)
{
    Fetched t;
    SAME(t.unpacked({ { "r/a.svg", "<!DOCTYPE svg [\n<!ENTITY ns_svg \"http://www.w3.org/2000/svg\">\n<!ENTITY ns_ai 'http://ns.adobe.com/x/'>]><svg xmlns=\"&ns_svg;\"/>" } }), Strs{ "a.svg" });
}
TEST(pictures_under_the_wrong_name)
{
    Fetched t;
    SAME(t.unpacked({ { "r/a.png", "<svg/>" }, { "r/b.svg", png() }, to("r/link.png", "a.png"), to("r/again.png", "link.png"), to("r/c.svg", "b.svg") }), Strs{ "a.svg", "again.svg", "b.png", "c.png", "link.svg" });
    for (auto *f : { "again.svg", "c.png" }) CHECK(is_file(path_join(t.dir, "root", f)));
}
static Str ico(int w, int h, const Str &body, int bits = 32, int64_t size = -1, int64_t start = -1)
{
    return le2(0) + le2(1) + le2(1) + Str{ (char)w, (char)h, 0, 0 } + le2(1) + le2(bits) + le(size < 0 ? body.size() : size) + le(start < 0 ? 22 : start) + body;
}
static Str bmp(int w, int h, const Str &px, int bits = 32) { return le(40) + le(w) + le(h * 2) + le2(1) + le2(bits) + le(0) + le(0) + le(0) + le(0) + le(0) + le(0) + px + Str(4 * (size_t)MAX(h, 0) % 100000, '\0'); }
TEST(windows_icons)
{
    Fetched t;
    Str px = "\1\2\3\4\1\2\3\4\5\6\7\10\5\6\7\10";                      // blue, green, red, opacity; the bottom row first
    Str whole = ico(2, 2, bmp(2, 2, px));
    SAME(t.unpacked({ { "r/disk.png", whole } }), Strs{ "disk.png" });
    auto p = own(gdk_pixbuf_new_from_file(path_join(t.dir, "root", "disk.png").c_str(), nullptr));
    CHECK(p && gdk_pixbuf_get_width(p) == 2 && gdk_pixbuf_get_height(p) == 2);
    if (p) { const guchar *x = gdk_pixbuf_read_pixels(p), *y = x + gdk_pixbuf_get_rowstride(p); CHECK(!memcmp(x, "\7\6\5\10", 4)); CHECK(!memcmp(y, "\3\2\1\4", 4)); }
    CHECK(picture(ico(16, 16, png())) == std::pair(Str(".png"), png()));
    Strs bad{ ico(2, 2, bmp(2, 2, px).substr(0, 44)), ico(2, 2, bmp(2, 2, px, 8)), ico(2, 2, bmp(-2, 2, px)), ico(2, 2, bmp(2, 1 << 29, px)), ico(2, 2, "x", 32, -1, 1u << 31), ico(2, 2, png(50000, 50000)), Str("\0\0\1\0", 4) };
    for (int n = 4; n < 60; n += 5) bad.push_back(whole.substr(0, n));
    for (auto &b : bad) CHECK(!picture(b));
}
TEST(nothing_leaves_the_folder)
{
    Fetched t;
    SAME(t.unpacked({ { "r/../../out.png", png() }, { "/abs/../x.png", png() }, { "r/a/../../../out.png", png() }, { "r/ok.png", png() }, { "r/a\nb.png", png() },
                      to("r/up", "../.."), to("r/etc", "/etc"), to("r/passwd.png", "/etc/passwd"), to("r/s.png", "../../a.tar.gz"), to("r/loop1.png", "loop2.png"), to("r/loop2.png", "loop1.png"),
                      to("r/d", "/tmp"), { "r/d/in.png", png() }, to("r/self", "."), to("r/gone.png", "nothing.png"), to("r/odd.png", "index.theme"), to("r/good.png", "ok.png") }),
         Strs{ "d/in.png", "good.png", "ok.png" });                     // d became a folder, not the link
    SAME(list(t.dir), Strs{ "a.tar.gz", "root" });
}
TEST(links_through_links)
{
    Fetched t;
    t.unpacked({ { "r/a/x.png", png() }, to("r/b", "a"), to("r/c", "b"), to("r/y.png", "c/x.png"), to("r/sneaky.png", "c/../../../a.tar.gz") });
    Str root = path_join(t.dir, "root");
    auto where = [&](const char *n) { char b[4096]; ssize_t k = readlink(path_join(root, n).c_str(), b, sizeof b); return Str(b, MAX(k, 0)); };
    SAME(where("c"), Str("a")); SAME(where("y.png"), Str("a/x.png")); CHECK(!l_exists(path_join(root, "sneaky.png")));
}
TEST(limits_and_damage)
{
    Fetched t;
    int64_t entries = MAX_ENTRIES, all = MAX_UNPACKED;
    MAX_ENTRIES = 2; CHECK(refused([&] { t.put({ { "r/0.png", png() }, { "r/1.png", png() }, { "r/2.png", png() } }); })); MAX_ENTRIES = entries;
    MAX_UNPACKED = 100; CHECK(refused([&] { t.put({ { "r/big.bin", Str(200, '0') } }); })); MAX_UNPACKED = all;
    Str noise(50000, '\0');
    for (auto &c : noise) c = (char)g_random_int();
    Str whole = archive({ { "r/a.png", png() }, { "r/noise", noise } });
    for (auto &data : { Str("not an archive"), Str(), whole.substr(0, whole.size() / 2) }) CHECK(refused([&] { t.put(data, "github.com/o/n"); }));
    SAME(list(t.stores), Strs{});
}

/* ---- themes ---- */
TEST(install_update_remove)
{
    Fetched t;
    Str i = t.put({ { "r/index.theme", index({ BIG }, "Old") }, { "r/128x128/apps/system-file-manager.png", png(128, 128) }, { "r/128x128/apps/old.png", png() } });
    SAME(i, Str("github.some-one.theme"));
    CHECK((t.names(i) == Map{ { "cheetah-finder.png", "system-file-manager.png" } }));
    CHECK(has(t.text(i), "Inherits=Cheetah,")); CHECK(has(t.text(i), "[128x128/apps]\nSize=128\nType=Scalable"));
    SAME(t.put({ { "r/index.theme", index({ BIG }, "New") }, { "r/128x128/apps/a.png", png(128, 128) } }), i);
    CHECK(!exists(path_join(t.icons, i, "128x128/apps/old.png")));
    CHECK(refused([&] { t.put({ { "r/readme.png", png() } }); }));      // a failure leaves what was there
    CHECK(has(t.text(i), "Name=New"));
    iconthemes::remove(i);
    SAME(list(t.stores), Strs{}); SAME(list(t.icons), Strs{});
}
TEST(only_its_own_are_removed)
{
    Fetched t;
    make_dirs(path_join(t.icons, "Mine")); make_dirs(path_join(t.icons, "github.mine"));
    CHECK(!symlink(t.dir.c_str(), path_join(t.icons, "github.other").c_str()));
    for (auto *i : { "Mine", "github.mine", "github.other", "Cheetah", "../icons" }) { SAME(store_of(i), Str()); iconthemes::remove(i); }
    SAME(list(t.icons), Strs{ "Mine", "github.mine", "github.other" });
}
TEST(several_in_one_repository)
{
    Fetched t;
    Vec<Thing> parts{ { "r/A/index.theme", index({ BIG }, "A") }, { "r/A/128x128/apps/a.png", png(128, 128) },
                      { "r/B/index.theme", index({ BIG }, "B", "Inherits=A,breeze\n") }, to("r/B/128x128/apps/a.png", "../../../A/128x128/apps/a.png"), { "r/B/128x128/apps/b.png", png(128, 128) } };
    SAME(t.put(parts), Str("github.some-one.theme.A"));
    Str i = t.put(parts, "https://github.com/some-one/theme/tree/main/B");
    SAME(i, Str("github.some-one.theme.B")); SAME(list(t.icons), Strs{ "github.some-one.theme.A", "github.some-one.theme.B" });
    CHECK(has(t.text(i), "Inherits=github.some-one.theme.A,Cheetah,")); CHECK(is_file(path_join(t.icons, i, "128x128/apps/a.png")));
    CHECK(refused([&] { t.put(parts, "https://github.com/some-one/theme/tree/main/C"); }));
}
TEST(names_that_mean_the_same)
{
    Fetched t;
    Str i = t.put({ { "r/index.theme", index({ BIG }) }, { "r/128x128/apps/preferences-system-bluetooth.png", png(128, 128) }, { "r/128x128/apps/drive-harddisk.png", png(128, 128) } });
    auto names = t.names(i);
    for (auto *n : { "blueman.png", "pref-bluetooth.png" }) SAME(names[n], Str("preferences-system-bluetooth.png"));
    SAME(names["drive-harddisk-system.png"], Str("drive-harddisk.png")); CHECK(!names.count("cheetah-finder.png"));
}
TEST(themes_added_earlier_get_new_names)
{
    Fetched t;
    Str drab = png(16, 16, { 90, 90, 90 });
    auto all = ALIASES;
    std::erase_if(ALIASES, [](auto &a) { return a.first == "cheetah-photos"; }); own_names_hook = [] { return Names(); };
    Str i = t.put({ { "r/index.theme", index({ BIG, SMALL, { "128x128/places", 128, "Fixed", "Places" } }, "Old", "Inherits=x\n") }, { "r/128x128/apps/f-spot.png", png(128, 128) }, { "r/128x128/apps/cheese.png", png(128, 128) },
                    { "r/128x128/places/folder.png", png(128, 128) }, { "r/16x16/places/folder.png", drab }, to("r/16x16/places/theirs.png", "folder.png") });
    ALIASES = all; own_names_hook = nullptr;
    auto before = t.names(i);
    CHECK(!before.count("cheetah-photos.png")); SAME(before["theirs.png"], Str("folder.png"));
    Str old = t.text(i);
    refresh();
    auto now = t.names(i);
    SAME(now["cheetah-photos.png"], Str("f-spot.png"));
    for (auto &x : before) SAME(now[x.first], x.second);
    auto groups = [](const Str &s) { Vec<Strs> out; for (auto &g : split(s, "\n\n")) { Strs l = lines_of(g); std::erase_if(l, [](auto &x) { return x.starts_with("X-Cheetah-Names="); }); std::sort(l.begin(), l.end()); out.push_back(l); } return out; };
    CHECK(groups(t.text(i)) == groups(old));
    struct stat a, b;                                                   // nothing to do the second time
    Str p = path_join(t.icons, i, "index.theme");
    stat(p.c_str(), &a); refresh(); stat(p.c_str(), &b); CHECK(a.st_ino == b.st_ino && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec);
}
TEST(the_browser_gets_a_compass_among_mac_icons)
{
    Fetched t;
    Strs icon{ "librewolf" };
    browser_icon_hook = [&] { return icon; };
    auto links = [&](const Str &i) { return t.links(i, "cheetah-browser"); };
    Vec<Thing> parts{ { "r/index.theme", index({ BIG }) }, { "r/128x128/apps/firefox.png", png(128, 128) } }, more = parts;
    more.push_back({ "r/128x128/apps/Safari.png", png(128, 128) });
    Str mac = t.put(parts, "github.com/x/Mac-OS-X-Cheetah"), safari = t.put(more, "github.com/x/macOS"), other = t.put(parts, "github.com/x/Theme"), box = t.put(parts, "github.com/x/os-xtra");
    CHECK((links(mac) == Map{ { "librewolf.svg", "cheetah-compass.svg" } })); CHECK((links(safari) == Map{ { "librewolf.png", "Safari.png" } }));
    for (auto &i : { other, box }) CHECK(!exists(path_join(t.icons, i, "cheetah-browser")));
    CHECK(Re("^Directories=.*,cheetah-browser$", "m").search(t.text(mac))); CHECK(!has(t.text(other), "cheetah-browser"));
    icon = { "firefox" }; browser();                                    // the drawing the theme has of it stays, for when it is not the default
    CHECK((links(mac) == Map{ { "firefox.svg", "cheetah-compass.svg" } })); CHECK((links(safari) == Map{ { "firefox.png", "Safari.png" } }));
    CHECK(is_file(path_join(t.icons, mac, "128x128/apps/firefox.png")));
    struct stat a, b;
    Str p = path_join(t.icons, mac, "cheetah-browser");
    stat(p.c_str(), &a); browser(); stat(p.c_str(), &b); CHECK(a.st_ino == b.st_ino);
    icon = {}; browser();
    CHECK(links(mac).empty() && links(safari).empty());
    for (auto &f : list(path_join(t.icons, mac))) CHECK(f[0] != '.');
}
TEST(mac_sets_added_earlier_get_the_compass)
{
    Fetched t;
    browser_icon_hook = [] { return Strs(); };
    Str i = t.put({ { "r/index.theme", index({ BIG }, "OS X") }, { "r/128x128/apps/a.png", png(128, 128) } }), p = path_join(t.icons, i, "index.theme");
    /* as an older Cheetah left it */
    Str old = Re("X-Cheetah-Names=.*").sub(swap_all(read_file(p), ",cheetah-browser\n", "\n"), "X-Cheetah-Names=old");
    write_file(p, old.substr(0, old.find("\n[cheetah-browser]"))); wipe(path_join(t.icons, i, "cheetah-browser"));
    browser_icon_hook = [] { return Strs{ "librewolf" }; }; refresh();
    SAME(list(path_join(t.icons, i, "cheetah-browser")), Strs{ "librewolf.svg" });
    CHECK(has(t.text(i), "[cheetah-browser]"));
}
TEST(plain_folders_the_index_forgot)
{
    Fetched t;
    Str x = t.text(t.put({ { "r/index.theme", index({ BIG }) }, { "r/128x128/apps/a.png", png(128, 128) }, { "r/24x24/status/battery-000.png", png(24, 24) }, { "r/24x24/odd/a.png", png(24, 24) } }));
    CHECK(has(x, "[24x24/status]\nSize=24\n")); CHECK(!has(x, "24x24/odd"));
}
TEST(index_is_not_trusted)
{
    Fetched t;
    Str x = t.text(t.put({ { "r/index.theme", index({ BIG, { "../../..", 16, "Fixed", "Places" }, { "/etc", 16, "Fixed", "Places" }, { "missing", 16, "Fixed", "Places" } }, "Test", "Inherits=../../x\nHidden=true\nExec=sh\n") }, { "r/128x128/apps/a.png", png(128, 128) } }));
    Strs groups;
    for (auto &m : Re("^\\[(.*)\\]", "m").all(x)) groups.push_back(m[1]);
    SAME(groups, Strs{ "Icon Theme", "128x128/apps" });
    for (auto *bad : { "..", "/etc", "Exec", "Hidden", "missing" }) CHECK(!has(x, bad));
}
TEST(grey_places_give_way_to_coloured_ones)
{
    Fetched t;
    Str drab = png(16, 16, { 90, 90, 90 });
    Str i = t.put({ { "r/index.theme", index({ SMALL, { "128x128/places", 128, "Fixed", "Places" } }) }, { "r/128x128/places/folder.png", png(128, 128) }, { "r/16x16/places/folder.png", drab }, to("r/16x16/places/inode-directory.png", "folder.png"),
                    { "r/16x16/places/user-trash.png", drab }, { "r/128x128/places/user-home.png", png(128, 128) }, { "r/16x16/places/user-home.png", png() } });
    SAME(list(path_join(t.icons, i, "16x16/places")), Strs{ "user-home.png" });         // the Trash is only there in small, so Cheetah's is used
}
TEST(tiny_drawings_are_not_enlarged)
{
    Fetched t;
    Str i = t.put({ { "r/index.theme", index({ SMALL, { "22x22/status", 22, "Fixed", "Status" } }) }, { "r/16x16/places/drive-harddisk.png", png() }, { "r/16x16/places/theirs.png", png() }, { "r/16x16/places/drive-harddisk-symbolic.png", png() }, { "r/22x22/status/nm-signal-50.png", png(22, 22) } });
    SAME(list(path_join(t.icons, i, "16x16/places")), Strs{ "theirs.png" }); SAME(list(path_join(t.icons, i, "22x22/status")), Strs{ "nm-signal-50.png" });
}
TEST(bitmaps_are_judged_by_their_true_size)
{
    Fetched t;
    Str i = t.put({ { "r/index.theme", index({ { "scalable/places", 16, "Scalable", "Places" }, { "128x128/places", 128, "Scalable", "Places" } }) }, { "r/scalable/places/folder.png", png() },
                    to("r/scalable/places/link.png", "folder.png"), { "r/scalable/places/user-home.svg", "<svg/>" }, { "r/128x128/places/folder.png", png(128, 128) } });
    SAME(list(path_join(t.icons, i, "scalable/places")), Strs{ "user-home.svg" }); CHECK(has(t.text(i), "Directories=128x128/places,scalable/places"));
}
TEST(folders_the_index_leaves_out)
{
    Fetched t;
    Str top = path_join(t.icons, t.put({ { "r/index.theme", index({ BIG, { "same", 128, "Fixed", "Places" } }) }, { "r/scalable/apps/a.png", png() }, { "r/scalable/apps/b.png", png(128, 128) }, to("r/128x128/apps/b.png", "../../scalable/apps/b.png"),
                                         to("r/128x128/apps/c.png", "b.png"), { "r/other/d.png", png(128, 128) }, to("r/same", "other") }));
    SAME(list(top), Strs{ "128x128", "index.theme", "other", "same" });
    SAME(list(path_join(top, "128x128/apps")), Strs{ "b.png", "c.png" }); SAME(list(path_join(top, "same")), Strs{ "d.png" });
    for (auto *f : { "b.png", "c.png" }) CHECK(is_file(path_join(top, "128x128/apps", f)));
}

/* ---- in the background ---- */
TEST(fetch_tells_how_far_it_is)
{
    Strs told; Str id, trouble; int done = 0;
    auto run = [&] { told.clear(); done = 0; auto f = Fetch::start("x", [&](Str t) { told.push_back(t); }, [&](Str i, Str t) { id = i; trouble = t; done++; }); return f; };
    install_hook = [](const Str &, const Progress &p, const Stopped &) { p(1000); p(1600000); p(1700000); p(-1); return Str("github.x"); };
    run(); CHECK(spin([&] { return done; })); SAME(id, Str("github.x")); SAME(told, Strs{ "Connecting to GitHub…", "Downloading: 1.6 MB", "Preparing the icons…" });
    install_hook = [](const Str &, const Progress &, const Stopped &) -> Str { throw Sentence("no"); };
    run(); CHECK(spin([&] { return done; })); SAME(id, Str()); SAME(trouble, Str("no"));
    install_hook = [](const Str &, const Progress &p, const Stopped &s) -> Str { while (!s()) g_usleep(1000); p(5000000); throw Cancelled(); };
    auto f = run(); f->stop(); CHECK(spin([&] { return done; })); SAME(id, Str()); SAME(trouble, Str()); SAME(told, Strs{ "Connecting to GitHub…" });
    install_hook = nullptr;
}

TEST(cheetah_has_every_name)
{
    std::set<Str> have;
    walk(data_path("icons/Cheetah"), [&](const Str &, Strs &, const Strs &files) { for (auto &f : files) if (f.ends_with(".svg")) have.insert(f.substr(0, f.size() - 4)); });
    Strs missing;
    for (auto &a : ALIASES) if (!have.count(a.first)) missing.push_back(a.first);
    SAME(missing, Strs{}); CHECK(have.size() > 40);
}
TESTS
