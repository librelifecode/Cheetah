/* Spelling: a red line under the words no dictionary knows, for any text view.  As cheetah/spelling.py. */
#pragma once
#include "ui.h"

namespace spelling {
struct Words {                                              // what one dictionary says about words, remembered
    Str tag;
    void *d = nullptr;
    std::map<Str, bool> seen;
    explicit Words(const Str &tag);
    bool right(const Str &word);
    Strs suggest(const Str &word, size_t most = 6);
    void accept(const Str &word, bool always);
};
Strs tags();                                                // the languages there are dictionaries for, such as en_GB
Str pick(const Str &want, const Strs &have, const Strs &locales);
Str language();
Str title(const Str &tag);
Words &words(const Str &tag);
Vec<std::pair<int, int>> mistakes(View text, const std::function<bool(const Str &)> &right);      // in characters

struct Checker : Obj {
    GtkTextView *view;
    GtkTextBuffer *buf;
    Str key;
    std::function<bool(GtkTextIter *)> reads;               // whether the text there is prose at all
    std::function<void(GtkTextIter *, GtkTextIter *)> prepare;      // before reads() is asked about a part
    GtkTextTag *tag;
    GtkTextMark *a, *b, *skipped = nullptr;                 // still to be looked at; the word that is still being typed
    guint timer = 0, idle_id = 0;
    int clicked = -1, watching = 0;
    bool dirty = false, closed = false;
    std::optional<std::pair<bool, Str>> state;
    Checker(GtkWidget *view, const char *key, std::function<bool(GtkTextIter *)> reads = nullptr);
    void close();
    void settings();
    bool on_() const;
    void again();
    void touch(const GtkTextIter *i, const GtkTextIter *j);
    bool step();
    Vec<std::pair<GtkTextIter, GtkTextIter>> find(GtkTextIter i, GtkTextIter j);
    void mark(const GtkTextIter *i, const GtkTextIter *j);
    void moved();
    bool next(GtkTextIter *x, GtkTextIter *y);              // selects the next word that looks wrong, from the cursor on and round to the top
    bool word_at(GtkTextIter i, GtkTextIter *x, GtkTextIter *y);
    void popup(GtkWidget *menu);
    void replace(int a, int b, const Str &fresh);
    void accept(const Str &word, bool always);
};
Item menu();                                                // the Spelling submenu of the Edit menu
Checker *install(Win *win, GtkWidget *view, const char *key, std::function<bool(GtkTextIter *)> reads = nullptr);
}
