#include "glyphs.h"

#include <unicode/uchar.h>

namespace glyphs {
static const std::pair<int, const char *> GROUPS[] = { { 0, "Smileys & Emotion" }, { 1, "People & Body" }, { 3, "Animals & Nature" }, { 4, "Food & Drink" }, { 5, "Travel & Places" },
    { 6, "Activities" }, { 7, "Objects" }, { 8, "Emoji Symbols" }, { 9, "Flags" } };
/* name, ranges of code points (inclusive), and which general categories to keep ("" for all printable) */
struct Block { const char *name; Vec<std::pair<int, int>> ranges; const char *keep; };
static const Block BLOCKS[] = {
    { "Arrows", { { 0x2190, 0x21FF }, { 0x27F0, 0x27FF }, { 0x2900, 0x297F }, { 0x2B00, 0x2B11 } }, "" },
    { "Currency", { { 0x24, 0x24 }, { 0xA2, 0xA5 }, { 0x58F, 0x58F }, { 0x60B, 0x60B }, { 0x9F2, 0x9F3 }, { 0xE3F, 0xE3F }, { 0x20A0, 0x20C0 }, { 0xFDFC, 0xFDFC } }, "S" },
    { "Maths", { { 0x2B, 0x2B }, { 0x3C, 0x3E }, { 0xAC, 0xAC }, { 0xB1, 0xB1 }, { 0xD7, 0xD7 }, { 0xF7, 0xF7 }, { 0x2200, 0x22FF }, { 0x27C0, 0x27EF }, { 0x2980, 0x29FF } }, "" },
    { "Numbers", { { 0xB2, 0xB3 }, { 0xB9, 0xB9 }, { 0xBC, 0xBE }, { 0x2070, 0x209C }, { 0x2150, 0x218B }, { 0x2460, 0x24FF } }, "" },
    { "Punctuation", { { 0x21, 0x2F }, { 0x3A, 0x40 }, { 0x5B, 0x60 }, { 0x7B, 0x7E }, { 0xA1, 0xBF }, { 0x2010, 0x205E }, { 0x2E00, 0x2E4F } }, "P" },
    { "Latin with Accents", { { 0xC0, 0x24F }, { 0x1E00, 0x1EFF } }, "L" },
    { "Greek", { { 0x370, 0x3FF } }, "L" },
    { "Cyrillic", { { 0x400, 0x52F } }, "L" },
    { "Symbols", { { 0xA6, 0xA9 }, { 0xAE, 0xB0 }, { 0xB6, 0xB6 }, { 0x2100, 0x214F }, { 0x2600, 0x26FF }, { 0x2700, 0x27BF } }, "S" },
    { "Shapes", { { 0x25A0, 0x25FF }, { 0x2B12, 0x2B59 } }, "" },
    { "Box Drawing", { { 0x2500, 0x259F } }, "" },
    { "Technical", { { 0x2300, 0x23FF }, { 0x2400, 0x2426 } }, "" },
};
const Strs TONES = { "Default", "Light", "Medium-Light", "Medium", "Medium-Dark", "Dark" };
static const size_t MAX_RECENT = 40;

static void append(Str &s, gunichar c) { char b[8]; s.append(b, g_unichar_to_utf8(c, b)); }
static std::u32string decoded(const Str &s)
{
    std::u32string out;
    for (const char *p = s.c_str(), *end = p + s.size(); p < end; p = g_utf8_next_char(p)) out += (char32_t)g_utf8_get_char(p);
    return out;
}

Str Item::text(int tone) const
{
    Str s;
    for (char32_t c : codes) if (c || tone) append(s, c ? c : 0x1F3FA + tone);
    return s;
}

/* unicodedata.name(), in small letters; "" if it has none */
static Str name_of(gunichar c)
{
    char b[256];
    UErrorCode e = U_ZERO_ERROR;
    int n = u_charName((UChar32)c, U_UNICODE_CHAR_NAME, b, sizeof b, &e);
    return U_FAILURE(e) || n <= 0 ? Str() : lower(Str(b, n));
}

Strs block_names() { Strs out; for (auto &b : BLOCKS) out.push_back(b.name); return out; }

static Vec<ItemP> block(const Str &name)
{
    Vec<ItemP> out;
    for (auto &b : BLOCKS) {
        if (name != b.name) continue;
        for (auto &[from, to] : b.ranges) for (int c = from; c <= to; c++) {
            int cat = u_charType(c);
            /* the categories that start with C, Z or M */
            if (cat == U_UNASSIGNED || cat == U_CONTROL_CHAR || cat == U_FORMAT_CHAR || cat == U_PRIVATE_USE_CHAR || cat == U_SURROGATE || cat == U_SPACE_SEPARATOR || cat == U_LINE_SEPARATOR
                || cat == U_PARAGRAPH_SEPARATOR || cat == U_NON_SPACING_MARK || cat == U_ENCLOSING_MARK || cat == U_COMBINING_SPACING_MARK) continue;
            if (*b.keep) {
                uint32_t m = U_MASK(cat), want = *b.keep == 'S' ? U_GC_S_MASK : *b.keep == 'P' ? U_GC_P_MASK : U_GC_L_MASK;
                if (Str(b.name) == "Currency") want = U_GC_SC_MASK;
                if (!(m & want)) continue;
            }
            Str n = name_of(c);
            if (!n.empty()) out.push_back(std::make_shared<Item>(Item{ std::u32string(1, c), n, {}, b.name }));
        }
    }
    return out;
}

Vec<ItemP> parse_emoji(GBytes *data)
{
    for (const char *kind : { "a(ausasu)", "a(auss)", "a(aussasu)", "a(ausas)" }) {
        GVariant *v = g_variant_ref_sink(g_variant_new_from_bytes(G_VARIANT_TYPE(kind), data, false));
        if (!g_variant_is_normal_form(v) || !g_variant_n_children(v)) { g_variant_unref(v); continue; }
        Vec<ItemP> out;
        for (size_t i = 0; i < g_variant_n_children(v); i++) {
            GVariant *row = g_variant_get_child_value(v, i);
            size_t n = g_variant_n_children(row);
            auto it = std::make_shared<Item>();
            int group = 8;
            bool words = false;
            for (size_t k = 0; k < n; k++) {
                GVariant *x = g_variant_get_child_value(row, k);
                if (k == 0) for (size_t j = 0; j < g_variant_n_children(x); j++) { guint32 c; g_variant_get_child(x, j, "u", &c); it->codes += (char32_t)c; }
                else if (k == 1) it->name = g_variant_get_string(x, nullptr);
                else if (!words && g_variant_is_of_type(x, G_VARIANT_TYPE_STRING_ARRAY)) { words = true; for (size_t j = 0; j < g_variant_n_children(x); j++) { const char *w; g_variant_get_child(x, j, "&s", &w); it->words.push_back(w); } }
                if (k == n - 1 && g_variant_is_of_type(x, G_VARIANT_TYPE_UINT32)) group = (int)g_variant_get_uint32(x);
                g_variant_unref(x);
            }
            g_variant_unref(row);
            if (it->codes.size() == 1 && it->codes[0] < 0x3300) it->codes += (char32_t)0xFE0F;       // old symbols need asking to be in colour
            for (auto &[g, title] : GROUPS) if (g == group) { it->group = title; out.push_back(it); break; }
        }
        g_variant_unref(v);
        return out;
    }
    return {};
}

Vec<ItemP> emoji()
{
    GBytes *b = g_resources_lookup_data("/org/gtk/libgtk/emoji/en.data", G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
    if (!b) return {};
    auto out = parse_emoji(b);
    g_bytes_unref(b);
    return out;
}

Strs Library::categories()
{
    std::set<Str> have;
    for (auto &i : emoji()) have.insert(i->group);
    Strs out;
    for (auto &[g, n] : GROUPS) if (have.count(n)) out.push_back(n);
    for (auto &b : BLOCKS) out.push_back(b.name);
    return out;
}

const Vec<ItemP> &Library::emoji()
{
    if (!emoji_) emoji_ = glyphs::emoji();
    return *emoji_;
}

const Vec<ItemP> &Library::items(const Str &category)
{
    auto i = blocks.find(category);
    if (i != blocks.end()) return i->second;
    for (auto &[g, n] : GROUPS) if (category == n) {
        Vec<ItemP> out;
        for (auto &x : emoji()) if (x->group == category) out.push_back(x);
        return blocks[category] = out;
    }
    return blocks[category] = block(category);
}

Vec<ItemP> Library::everything()
{
    Vec<ItemP> out = emoji();
    for (auto &b : BLOCKS) for (auto &i : items(b.name)) out.push_back(i);
    return out;
}

ItemP Library::find(const Str &text)
{
    if (!index) {
        index.emplace();
        for (auto &i : everything()) index->emplace(swap_all(i->text(0), "\ufe0f", ""), i);
    }
    Str bare;
    for (char32_t c : decoded(text)) if (!(c >= 0x1F3FB && c <= 0x1F3FF) && c != 0xFE0F) append(bare, c);
    auto i = index->find(bare.empty() ? text : bare);
    if (i != index->end()) return i->second;
    if (text.empty()) return nullptr;
    auto codes = decoded(text);
    Str n = name_of(codes[0]);
    return std::make_shared<Item>(Item{ codes, n.empty() ? "character" : n, {}, "" });
}

Vec<ItemP> Library::search(const Str &query, size_t limit)
{
    Str q = lower(strip(query));
    if (q.empty()) return {};
    if (q.starts_with("u+")) {
        Str h = strip(q.substr(2));
        char *end = nullptr;
        long long c = h.empty() || h[0] == '-' ? -1 : std::strtoll(h.c_str(), &end, 16);
        if (c < 0 || *end) return {};
        if (c > 31 && c < 0x110000 && !(c >= 0xD800 && c < 0xE000)) { Str s; append(s, (gunichar)c); return { find(s) }; }
        return {};
    }
    if (std::any_of(q.begin(), q.end(), [](char c) { return (unsigned char)c > 127; })) return { find(strip(query)) };
    Strs words = words_of(q);
    Vec<ItemP> best, rest;
    std::set<Str> seen;
    for (auto &i : everything()) {
        Str key = i->text(0);
        if (seen.count(key)) continue;
        Str name = lower(i->name), hay = name;
        for (auto &w : i->words) hay += " " + w;
        hay = " " + swap_all(hay, "-", " ");
        bool all = true;
        for (auto &w : words) all &= has(hay, " " + w) || has(i->words, w);
        if (!all) continue;
        seen.insert(key);
        bool whole = true;
        for (auto &w : words) whole &= has(" " + name + " ", " " + w + " ");
        (whole ? best : rest).push_back(i);
    }
    best.insert(best.end(), rest.begin(), rest.end());
    if (best.size() > limit) best.resize(limit);
    return best;
}

Strs recent_list(const Str &value)
{
    Strs out;
    for (auto &g : split(value, " ")) if (!g.empty() && out.size() < MAX_RECENT) out.push_back(g);
    return out;
}

Str recent_add(const Str &value, const Str &glyph)
{
    Strs out{ glyph };
    for (auto &g : recent_list(value)) if (g != glyph && out.size() < MAX_RECENT) out.push_back(g);
    return join(" ", out);
}

Str codepoints(const Str &text)
{
    Strs out;
    for (char32_t c : decoded(text)) if (c != 0xFE0F) out.push_back(fmt("U+%04X", (unsigned)c));
    return join(" ", out);
}
}
