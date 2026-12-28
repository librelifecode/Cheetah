/* The characters and emoji Characters offers, and searching them.  As cheetah/glyphs.py. */
#pragma once
#include "base.h"

namespace glyphs {
struct Item {
    std::u32string codes;                                   // a 0 is where the skin tone goes
    Str name;
    Strs words;
    Str group;
    Str text(int tone = 0) const;                           // the glyph itself
};
using ItemP = std::shared_ptr<Item>;
extern const Strs TONES;
Strs block_names();
Vec<ItemP> parse_emoji(GBytes *data);                       // GTK's table of emoji
Vec<ItemP> emoji();

struct Library {                                            // everything, read when it is first wanted
    Library() = default;
    explicit Library(Vec<ItemP> emoji_items) : emoji_(std::move(emoji_items)) {}
    Strs categories();
    const Vec<ItemP> &emoji();
    const Vec<ItemP> &items(const Str &category);
    Vec<ItemP> everything();
    ItemP find(const Str &text);                            // the item for a glyph, in any skin tone
    Vec<ItemP> search(const Str &query, size_t limit = 600);
private:
    std::optional<Vec<ItemP>> emoji_;
    std::map<Str, Vec<ItemP>> blocks;
    std::optional<std::map<Str, ItemP>> index;
};

Strs recent_list(const Str &value);
Str recent_add(const Str &value, const Str &glyph);
Str codepoints(const Str &text);
}
