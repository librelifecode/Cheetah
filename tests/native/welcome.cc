/* The welcome window: its notes, its switch and its icon button.  As tests/test_welcome.py. */
#include "check.h"
static Strs said;
static GtkWidget *kept_alert(Parent, View, View detail = "", AlertLook = {}, std::function<void(Str)> = nullptr) { said.emplace_back(detail); return nullptr; }
#define alert kept_alert
#undef PROGRAM
#define PROGRAM(Class)
#include "../../src/programs/welcome.cc"
#undef alert

TEST(reading)
{
    Str p = TMP + "/n.md";
    write_file(p, "# Title\n- not shown\n\n## B\n\n- one\n  goes on\n- two\n## A\n- x\n");
    SAME(notes(p), Notes{ { "B", { "one goes on", "two" } }, { "A", { "x" } } }); CHECK(notes(p + "?").empty());
}
TEST(the_shipped_notes) { auto n = notes(); std::set<Str> t; CHECK(!n.empty()); for (auto &[a, c] : n) { CHECK(!a.empty() && !c.empty()); t.insert(a); } SAME(t.size(), n.size()); }
TEST(first_page_) { SAME(Str(first_page("B", "")), "welcome"); SAME(Str(first_page("B", "B")), "welcome"); SAME(Str(first_page("B", "A")), "new"); SAME(Str(first_page("", "A")), "welcome"); }

static Keep<Welcome> window()
{
    if (!gdk_display_get_default()) SKIP("needs a display");
    static WelcomeApp *app = [] { auto *a = new WelcomeApp(G_APPLICATION_NON_UNIQUE); g_application_register(G_APPLICATION(a->App::app), nullptr, nullptr); return a; }();
    conf.unset("welcome", "startup"); conf.unset("welcome", "seen"); conf.unset("appearance", "icon_theme"); said.clear();
    return new Welcome(app);
}
TEST(switch_and_notes_after_an_update)
{
    auto w = window();
    CHECK(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w->startup))); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w->startup), false); CHECK(!conf.flag("welcome", "startup", true));
    SAME(w->page(), "welcome"); SAME(conf.text("welcome", "seen"), notes()[0].first);
    conf.set("welcome", "seen", "older"); Keep<Welcome> v = new Welcome(w->app); SAME(v->page(), "new"); v->destroy(); w->destroy();
}
TEST(nothing_is_fetched_until_the_button_is_pressed)
{
    auto w = window();
    Strs got;
    iconthemes::install_hook = [&](const Str &a, auto &, auto &) { got.push_back(a); return Str("github.x"); };
    for (int n = 0; n < 3; n++) w->go_on();
    spin([] { return false; }, .1); CHECK(got.empty());
    gtk_button_clicked(GTK_BUTTON(w->get_theme)); SAME(Str(gtk_button_get_label(GTK_BUTTON(w->get_theme))), "Stop");
    CHECK(spin([&] { return !w->fetching; })); SAME(got, Strs{ THEME }); SAME(conf.text("appearance", "icon_theme"), "github.x"); w->destroy();
}
TEST(trouble_changes_nothing)
{
    auto w = window();
    iconthemes::install_hook = [](auto &, auto &, auto &) -> Str { throw iconthemes::Sentence("no"); };
    gtk_button_clicked(GTK_BUTTON(w->get_theme)); CHECK(spin([&] { return !w->fetching; })); SAME(said, Strs{ "no" }); SAME(conf.text("appearance", "icon_theme"), "Cheetah"); w->destroy();
}
TEST(closing_stops_the_download)
{
    auto w = window();
    iconthemes::install_hook = [](auto &, auto &, auto &stopped) -> Str { while (!stopped()) g_usleep(10000); throw iconthemes::Cancelled(); };
    gtk_button_clicked(GTK_BUTTON(w->get_theme)); auto f = w->fetching; w->destroy(); CHECK(f->stopped); CHECK(spin([&] { return !w->fetching; }));
}
TESTS
