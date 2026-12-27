/* Icons as cairo surfaces, and thumbnails made in the background and shared with other programs
 * through ~/.cache/thumbnails.  As cheetah/finder/images.py. */
#pragma once
#include "ui.h"

namespace images {
struct Cache {                                              // drawing data that goes from an item to the one that replaces it (item.cache in Python)
    bool looked = false;                                    // whether thumb means anything ("thumb" in item.cache)
    Ref<GdkPixbuf> thumb;
    std::array<int, 3> surf_key{ -1, -1, -1 };              // size, scale, thumbs
    Surface surf;                                           // no surface: not drawn yet
    Str text_key;                                           // for the canvas: the name under the icon
    Ref<PangoLayout> text;
};
struct Thing : Obj {                                        // what there is to know about a file here; the Finder's Item is one, and what Photos asks for too
    Str uri, path, ctype;                                   // path is "" when it has none
    bool is_dir = false, broken = false;
    int64_t size = -1, mtime = 0;
    Ref<GIcon> icon;
    std::shared_ptr<Cache> cache = std::make_shared<Cache>();
    virtual Str emblem() { return ""; }                     // "alias", "locked" or ""
};

Surface icon_surface(GIcon *icon, int size, int scale = 1);             // the themed icon at exactly size logical pixels
std::pair<double, double> surface_size(cairo_surface_t *s);             // in logical pixels
bool can_thumbnail(const Thing *item);
Ref<GdkPixbuf> thumbnail(Thing *item, int size, std::function<void()> ready);            // at most 256 px wide if we have one; otherwise none, and ready() runs later on the main loop once it has been made
Surface item_surface(Thing *item, int size, int scale, std::function<void()> ready, bool thumbs = true);           // its thumbnail with a paper edge, or its icon
}
