/* Spelling: what counts as a word, which dictionary is taken, and the marks in a text view.  As tests/test_spelling.py. */
#include "check.h"
#include "../../src/programs/spelling.h"
using namespace spelling;

static Strs wrong(const Str &t, const Strs &known) { Strs out; for (auto &m : mistakes(t, [&](const Str &w) { return has(known, w); })) out.push_back(cut(t, m.first, m.second)); return out; }
static void english() { if (!has(tags(), "en_US")) SKIP("needs an English dictionary"); }

TEST(words)
{
    SAME(wrong("Helo, big wrld!", { "big" }), Strs{ "Helo", "wrld" });
    SAME(wrong("don’t (dont) “naïve”", { "don’t" }), Strs{ "dont", "naïve" });
    SAME(wrong("well-knwon", { "well" }), Strs{ "knwon" });
}
TEST(what_is_not_prose) { SAME(wrong("http://exmple.com me@exmple.com www.exmple.com /usr/shre ~/fiels some_nme foo.py 12kg a/b", {}), Strs{}); }
TEST(which_dictionary)
{
    const Strs have{ "de_AT", "de_DE", "en_GB", "en_US", "fr" };
    const struct { Str want; Strs loc; Str got; } rows[] = { { "fr", { "en_GB" }, "fr" }, { "xx", { "en_GB.UTF-8", "en_GB", "en", "C" }, "en_GB" }, { "", { "en" }, "en_US" }, { "", { "de" }, "de_DE" }, { "", { "de_CH" }, "de_DE" }, { "", { "fr_CA" }, "fr" }, { "", { "ja_JP" }, "" }, { "", { "C" }, "" } };
    for (auto &r : rows) SAME(pick(r.want, have, r.loc), r.got);
}
TEST(dictionary)
{
    english();
    Words w("en_US");
    for (auto *x : { "sentence", "don’t", "NATO", "cheetahWM" }) CHECK(w.right(x));
    CHECK(!w.right("sentense")); CHECK(has(w.suggest("sentense"), "sentence")); CHECK(has(w.suggest("dosn’t"), "doesn’t"));
    w.accept("sentense", false); CHECK(w.right("sentense"));
}

struct View_ {
    Ref<GtkWidget> v{ gtk_text_view_new() };
    GtkTextBuffer *b;
    Keep<Checker> c;
    View_() { english(); conf.set("spelling", "language", "en_US"); conf.set("spelling", "textedit", true); b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v.p)); c = new Checker(v, "textedit"); }
    ~View_() { c->close(); }
    void text(const Str &t) { gtk_text_buffer_set_text(b, t.c_str(), -1); }
    Strs marked()
    {
        spin([&] { return !(c->dirty || c->timer || c->idle_id); }, 3);
        Strs out;
        GtkTextIter i, j;
        gtk_text_buffer_get_start_iter(b, &i);
        for (;;) {
            if (gtk_text_iter_starts_tag(&i, c->tag)) { j = i; gtk_text_iter_forward_to_tag_toggle(&j, c->tag); out.push_back(take(gtk_text_iter_get_text(&i, &j))); i = j; }
            else if (!gtk_text_iter_forward_to_tag_toggle(&i, c->tag)) return out;
        }
    }
};
TEST(marks_follow_the_text)
{
    View_ v;
    GtkTextIter i, x, y;
    v.text("A quik fox.\nIt jumps ovre it."); SAME(v.marked(), Strs{ "quik", "ovre" });
    gtk_text_buffer_get_iter_at_offset(v.b, &i, 3); CHECK(v.c->word_at(i, &x, &y)); SAME(take(gtk_text_iter_get_text(&x, &y)), "quik");
    v.c->replace(gtk_text_iter_get_offset(&x), gtk_text_iter_get_offset(&y), "quick"); SAME(v.marked(), Strs{ "ovre" });
    gtk_text_buffer_get_start_iter(v.b, &i); gtk_text_buffer_insert(v.b, &i, "Teh end. ", -1); SAME(v.marked(), Strs{ "Teh", "ovre" });
}
TEST(next_goes_round)
{
    View_ v;
    GtkTextIter i, x, y;
    v.text("Teh fox\njumps ovre"); gtk_text_buffer_get_start_iter(v.b, &i); gtk_text_buffer_place_cursor(v.b, &i);
    Strs got;
    for (int n = 0; n < 3; n++) { CHECK(v.c->next(&x, &y)); got.push_back(take(gtk_text_iter_get_text(&x, &y))); }
    SAME(got, Strs{ "Teh", "ovre", "Teh" });
    v.text("All is well."); CHECK(!v.c->next(&x, &y));
}
TEST(long_text_and_switch)
{
    View_ v;
    Str t;
    for (int n = 0; n < 1000; n++) t += "good words\n";
    v.text(t + "bda"); SAME(v.marked(), Strs{ "bda" });
    conf.set("spelling", "textedit", false); v.c->settings(); SAME(v.marked(), Strs{});
}
TESTS
