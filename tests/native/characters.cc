/* Characters: the table of emoji, the blocks of symbols and searching them.  As tests/test_characters.py. */
#include "check.h"
#include "../../src/programs/glyphs.h"

static glyphs::Library library()
{
    GVariantBuilder rows;
    g_variant_builder_init(&rows, G_VARIANT_TYPE("a(ausasu)"));
    auto row = [&](Vec<guint32> codes, const char *name, Vec<const char *> words, guint32 group) {
        g_variant_builder_add_value(&rows, g_variant_new("(@au s @as u)", g_variant_new_fixed_array(G_VARIANT_TYPE_UINT32, codes.data(), codes.size(), 4), name, g_variant_new_strv(words.data(), words.size()), group));
    };
    row({ 0x1F600 }, "grinning face", { "happy", "smile" }, 0); row({ 0x1F44D, 0 }, "thumbs up", { "yes" }, 1); row({ 0x1F3F4, 0xE0067 }, "flag", { "x" }, 9); row({ 0x1F3FB }, "light", {}, 2);
    GVariant *v = g_variant_ref_sink(g_variant_builder_end(&rows));
    GBytes *b = g_variant_get_data_as_bytes(v);
    glyphs::Library lib(glyphs::parse_emoji(b));
    g_bytes_unref(b); g_variant_unref(v);
    return lib;
}

TEST(table)
{
    auto lib = library();
    Strs names;
    for (auto &i : lib.emoji()) names.push_back(i->name);
    SAME(names, Strs{ "grinning face", "thumbs up", "flag" });          // components are left out
    GBytes *junk = g_bytes_new_static("\1\2\3", 3);
    CHECK(glyphs::parse_emoji(junk).empty());
    g_bytes_unref(junk);
    CHECK(glyphs::emoji().size() > 1000);
}

TEST(tone)
{
    auto lib = library();
    auto thumb = lib.items("People & Body")[0];
    SAME(thumb->text(0), "👍"); SAME(thumb->text(3), "👍🏽");
    CHECK(lib.find(thumb->text(5)) == thumb);
}

TEST(search)
{
    auto lib = library();
    SAME(lib.search("happy")[0]->name, "grinning face");
    SAME(lib.search("rightwards arrow")[0]->text(), "→");
    SAME(lib.search("U+20AC")[0]->name, "euro sign");
    SAME(lib.search("é")[0]->name, "latin small letter e with acute");
    CHECK(lib.search("U+D800").empty()); CHECK(lib.search("zzzz").empty());
}

TEST(blocks)
{
    auto lib = library();
    for (auto &name : glyphs::block_names()) {
        CHECK(!lib.items(name).empty());
        for (auto &i : lib.items(name)) CHECK(!has(i->text(), " "));
    }
}

TEST(recent)
{
    auto arrow = [](int i) { char b[8]; return Str(b, g_unichar_to_utf8(0x2190 + i, b)); };
    Str v;
    for (int i = 0; i < 50; i++) v = glyphs::recent_add(v, arrow(i));
    v = glyphs::recent_add(v, arrow(30));
    auto got = glyphs::recent_list(v);
    SAME(got.size(), (size_t)40); SAME(got[0], arrow(30));
    SAME(std::set<Str>(got.begin(), got.end()).size(), (size_t)40);
    SAME(glyphs::codepoints("é→"), "U+00E9 U+2192");
}
TESTS
