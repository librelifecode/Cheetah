/* What takes up a disk: reading a folder and all in it, and where things go in the three pictures of
 * it that Disk Usage draws.  Nothing here has a window. */
#pragma once
#include "base.h"

#include <array>
#include <mutex>

namespace disk {

enum Kind : uint8_t { PICTURES, VIDEOS, MUSIC, DOCUMENTS, ARCHIVES, PROGRAMS, OTHER, KINDS };
extern const char *const KIND_NAMES[KINDS];
Kind kind_of(View name);

struct Node {
    Str name;                               // of the top one, the whole path
    Node *parent = nullptr;
    Vec<std::unique_ptr<Node>> kids;        // the largest first
    uint64_t size = 0;                      // the room it takes on the disk, with all that is in it
    uint64_t files = 0;                     // the files in it
    Kind kind = OTHER;                      // of a folder, the kind that takes the most of it
    bool dir = false, unread = false, other_disk = false;

    Str path() const;
    int depth() const;
    bool inside(const Node *of) const;      // or is it
};

struct Progress {                           // what a scan in another thread tells while it goes
    std::atomic<bool> stop{ false };
    std::atomic<uint64_t> files{ 0 }, bytes{ 0 }, unread{ 0 };
    Str where() { std::lock_guard<std::mutex> l(lock); return at; }
    void now(const Str &p) { std::lock_guard<std::mutex> l(lock); at = p; }
private:
    std::mutex lock;
    Str at;
};

/* Links are not followed, a file with several names counts once, and other disks mounted inside are
 * left out unless asked for.  NULL if it was stopped or the folder cannot be looked at. */
std::unique_ptr<Node> scan(const Str &path, Progress &p, bool other_disks = false);
void take_out(Node *n);                     // it is gone from the disk: n is destroyed, those above get smaller
Vec<Node *> largest_files(Node *top, size_t most);
std::array<std::pair<uint64_t, uint64_t>, KINDS> by_kind(const Node *top);        // bytes and files of each

/* ---- the pictures ----  Shapes later in the list lie on those before them. */
struct Shape {
    Node *node;                             // NULL: the many small things that are not drawn one by one
    int level;                              // 0 is what is right in the folder shown
    double x, y, w, h;                      // a box; of an arc or a circle x, y is the middle
    double from = 0, to = 0, inner = 0, outer = 0;          // an arc: angles from the top, clockwise; a circle: outer
    double turn = 0;                        // where it lies in the whole, 0 to 1, for its colour
    bool hit(double px, double py) const;
    enum Form { ARC, BOX, CIRCLE } form;
};
using Shapes = Vec<Shape>;
Shapes rings(Node *top, double cx, double cy, double radius, int levels = 4);
Shapes boxes(Node *top, double x, double y, double w, double h, int levels = 3);
Shapes bubbles(Node *top, double cx, double cy, double radius);

}
