/* What Quick Look finds out about files, apart from its panel. */
#pragma once
#include "model.h"

namespace finder {
Str local_path(const model::Item *i);                       // Where the contents can be read, also for things in the Trash.
Str kind_of(const model::Item *i);                          // How an item is shown: folder, picture, pdf, media, archive, office, text or other.
Str office_text(const Str &path);                           // The words in an OpenDocument or Office Open XML file, one paragraph a line. Empty if there is no getting at them.
std::pair<int, int> fitted(std::pair<double, double> size, std::pair<double, double> room, std::pair<int, int> smallest = { 300, 200 });      // The size for something with a shape of its own: never enlarged, never larger than the room there is.
}
