/* Saving pictures in other formats, shared by Preview and the Finder's Convert Image.  As cheetah/pictures.py.
 * Errors are Troubles with the words to show; one without a domain (what was a ValueError) means that the format cannot be written. */
#pragma once
#include "ui.h"

namespace pictures {
struct Format { const char *kind, *label, *ext; };          // saver name, menu label, extension
extern const Vec<Format> FORMATS;
bool lossy(View kind);
Vec<Format> writable();                                     // only those this computer can write
bool can_write(View kind);
const std::set<Str> &readable_types();
Str kind_for(View path);                                    // by the extension; "" for none
Ref<GdkPixbuf> flat(GdkPixbuf *pb);                         // on white, for formats without transparency
Ref<GdkPixbuf> fit_icon(GdkPixbuf *pb);
void save(GdkPixbuf *pb, const Str &path, Str kind = "", double quality = 90);           // safely: to a temporary name first, then over the target
Ref<GdkPixbuf> load(const Str &path);
Str free_path(const Str &folder, const Str &base, const Str &ext);
Str convert(const Str &src, const Str &kind, double quality = 90, const Str &folder = "");         // a copy in another format beside it, or in folder; its path
bool is_picture(const Str &content_type);
}
