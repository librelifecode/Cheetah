/* The Finder without its windows: places on the desktop, and what Quick Look makes of files. */
#include "check.h"
#define PROGRAM(x)
#include "../../src/programs/finder.cc"
#include "../../src/programs/quicklook.h"


static Str cells(const Ordered<Cell> &c)
{
    Strs v;
    for (auto &[k, p] : c.row) v.push_back(fmt("%s %d,%d", k, p.first, p.second));
    std::sort(v.begin(), v.end());
    return join("; ", v);
}
static Ordered<Cell> places(std::initializer_list<std::pair<Str, Cell>> l) { Ordered<Cell> o; for (auto &[k, p] : l) o.set(k, p); return o; }

TEST(on_grid)
{
    auto want = places({ { "new", { 100, 110 } }, { "old", { 100, 102 } }, { "far", { 900, 900 } }, { "x", { 190, 10 } } });
    SAME(cells(on_grid(want, 3, 3, 100, 94)), "far 300,196; new 100,196; old 100,102; x 200,8");         // what is in its cell stays there
    SAME(cells(on_grid(places({ { "a", { 1, 1 } }, { "b", { 5, 5 } } }), 1, 1, 100, 94)), "a 100,8; b 5,5");           // no room: left alone
}

TEST(fitting_a_shape)
{
    auto t = [](std::pair<int, int> p) { return fmt("%dx%d", p.first, p.second); };
    SAME(t(fitted({ 4000, 3000 }, { 800, 700 })), "800x600");
    SAME(t(fitted({ 640, 480 }, { 800, 700 })), "640x480");   // never enlarged
    SAME(t(fitted({ 20, 20 }, { 800, 700 })), "300x200");
    SAME(t(fitted({ 1000, 100 }, { 800, 700 }, { 360, 200 })), "800x200");
}

static Str zip(const Str &name, const Str &inside, const Str &text)
{
    Str d = temp_dir("cheetah-test-"), f = path_join(d, name), in = path_join(d, inside);
    make_dirs(dir_name(in));
    write_file(in, text);
    Str out, err;
    int st;
    const char *a[] = { "python3", "-c", "import sys,zipfile\nwith zipfile.ZipFile(sys.argv[1],'w') as z: z.write(sys.argv[2],sys.argv[3])", f.c_str(), in.c_str(), inside.c_str(), nullptr };
    g_spawn_sync(nullptr, (char **)a, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr, &st, nullptr);
    return f;
}

TEST(words_of_a_document)
{
    SAME(office_text(zip("a.docx", "word/document.xml", "<w:document><w:p><w:r><w:t>Dear &amp; all,</w:t></w:r></w:p><w:p>Second<w:tab/>part<w:br/>&#233;&lt;b&gt;</w:p></w:document>")), "Dear & all,\nSecond\tpart\né<b>");
    SAME(office_text(zip("a.odt", "content.xml", "<office:automatic-styles x=\"1\">no\nno</office:automatic-styles><office:scripts/><text:h>Title</text:h><text:p/><text:p>a</text:p><text:p></text:p><text:p></text:p><text:p></text:p><text:p>b</text:p>")), "Title\na\n\nb");
    SAME(office_text(zip("a.zip", "other.xml", "<text:p>x</text:p>")), "");
    SAME(office_text("/nowhere"), "");
}

TEST(kinds_for_quick_look)
{
    Str d = temp_dir("cheetah-test-");
    auto kind = [&](const char *name, const Str &data) { write_file(path_join(d, name), data); return kind_of(item_for(uri_of(path_join(d, name)))); };
    SAME(kind("a.txt", "hello"), "text"); SAME(kind("a.py", "import os"), "text"); SAME(kind("a.json", "{}"), "text");
    SAME(kind("a.png", "\x89PNG\r\n\x1a\n"), "picture"); SAME(kind("a.svg", "<svg xmlns=\"http://www.w3.org/2000/svg\"/>"), "picture");
    SAME(kind("a.pdf", "%PDF-1.4"), "pdf"); SAME(kind("a.mp3", "ID3"), "media"); SAME(kind("a.zip", "PK\3\4"), "archive"); SAME(kind("a.docx", "PK\3\4"), "office");
    SAME(kind("noname", Str("\0\1\2\xff", 4)), "other");
    SAME(kind_of(item_for(uri_of(d))), "folder");
}

TESTS
