/* Calculator, with a paper tape and scientific keys. */
#include "calc.h"
#include "ui.h"

#include <cmath>

static const Vec<Vec<const char *>> KEYS = { { "MC", "M+", "M−", "MR" }, { "C", "±", "÷", "×" }, { "7", "8", "9", "−" }, { "4", "5", "6", "+" }, { "1", "2", "3", "=" }, { "0", nullptr, ".", nullptr } };
static const Vec<Vec<const char *>> SCI = { { "(", ")", "%" }, { "sin", "cos", "tan" }, { "asin", "acos", "atan" }, { "x²", "√", "xʸ" }, { "ln", "log", "eˣ" }, { "x!", "1/x", "π" } };

struct Calc : Window {
    calc::Engine e;
    std::map<Str, GtkWidget *> caps;
    GtkWidget *lcd, *mark, *sci, *paper, *tape_box;

    explicit Calc(App *app) : Window(app, "Calculator", 0, 0, false)
    {
        static const struct { bool scientific = conf.flag("calculator", "scientific", false), tape = conf.flag("calculator", "tape", false), degrees = conf.flag("calculator", "degrees", false); } states;     // as they were when the program started
        act_flag("scientific", states.scientific, [this](bool on) { show(sci, on); conf.set("calculator", "scientific", on); gtk_window_resize(w, 1, 1); });
        act_flag("tape", states.tape, [this](bool on) { show(tape_box, on); conf.set("calculator", "tape", on); gtk_window_resize(w, 1, 1); });
        act_flag("degrees", states.degrees, [this](bool on) { e.rad = !on; conf.set("calculator", "degrees", on); });
        lcd = label("0", "", { .x = 1, .ellipsize = PANGO_ELLIPSIZE_START });
        PangoAttrList *big = pango_attr_list_new();
        pango_attr_list_insert(big, pango_attr_size_new(20 * PANGO_SCALE)); gtk_label_set_attributes(GTK_LABEL(lcd), big); pango_attr_list_unref(big);
        mark = label("", "aqua-small");
        GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); style(top, "lcd"); pack(top, mark, false, 6); pack(top, lcd, true, 8);
        sci = grid(SCI);
        GtkWidget *main = grid(KEYS);
        for (auto *g : { sci, main }) style(g, "calc");
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10); pack(row, sci); pack(row, main, true);
        GtkWidget *body = vbox({ top, row }, { .spacing = 10, .margin = 12 });
        paper = mk(GTK_TYPE_TEXT_VIEW, { { "editable", false }, { "cursor-visible", false }, { "justification", GTK_JUSTIFY_RIGHT }, { "right-margin", 6 } });
        tape_box = scrolled(paper, { .frame = true }); gtk_widget_set_size_request(tape_box, 150, -1); margins(tape_box, -1, 12, 12, 12);
        GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); pack(h, body, true); pack(h, tape_box);
        pack(box, h, true);
        on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return key(e); });
        show_all();
        show(sci, conf.flag("calculator", "scientific", false)); show(tape_box, conf.flag("calculator", "tape", false));
        e.rad = !conf.flag("calculator", "degrees", false);
    }

    GtkWidget *grid(const Vec<Vec<const char *>> &rows)
    {
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 6 }, { "row-spacing", 6 }, { "row-homogeneous", true }, { "column-homogeneous", true } });
        for (size_t y = 0; y < rows.size(); y++) for (size_t x = 0; x < rows[y].size(); x++) {
            const char *k = rows[y][x];
            if (!k) continue;
            GtkWidget *b = caps[k] = mk(GTK_TYPE_BUTTON, { { "label", k }, { "can-focus", false } });
            on(b, "clicked", [this, k = Str(k)] { push(k); });
            if (Str(k) == "=") style(b, "default");
            gtk_grid_attach(GTK_GRID(g), b, (int)x, (int)y, Str(k) == "0" ? 2 : 1, Str(k) == "=" ? 2 : 1);
        }
        return g;
    }

    void push(const Str &k)
    {
        if (calc::is_digit(k) || k == ".") e.digit(k);
        else if (k == "C") { if (e.fresh || e.text == "0") e.clear(); else { e.text = "0"; e.fresh = true; } }
        else if (calc::is_operator(k)) e.operator_(k);
        else if (k == "=") e.equals();
        else if (k == "(" || k == ")") e.paren(k == "(");
        else if (k == "MC" || k == "MR" || k == "M+" || k == "M−") e.mem(k);
        else if (k == "π") e.constant(M_PI);
        else e.unary(k);
        set_label(lcd, pretty(e.text));
        set_label(mark, (e.memory.zero() ? Str() : Str("M ")) + (e.stack.empty() ? Str() : e.stack.back().op));
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(paper)), join("\n", e.tape).c_str(), -1);
        idle([me = Keep<Calc>(this)] {
            if (me->gone) return;
            GtkTextIter end;
            gtk_text_buffer_get_end_iter(gtk_text_view_get_buffer(GTK_TEXT_VIEW(me->paper)), &end); gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(me->paper), &end, 0, false, 0, 0);
        });
    }

    static Str pretty(Str t)
    {
        if (has(t, "e") || !calc::is_digit(cut(lstrip(t, "-"), 0, 1))) return t;
        bool minus = t.starts_with("-");
        Parts p = partition(minus ? t.substr(1) : t, ".");
        Str n;
        for (auto c : chars(p.a)) { int v = g_unichar_digit_value(c); if (v < 0) throw Trouble("not a whole number: " + p.a); n += (char)('0' + v); }       // a ² is a digit, but not of a number
        return (minus ? "-" : "") + grouped(to_int(n).value_or(0)) + p.sep + p.b;
    }

    /* The key goes down on the screen as well when it is typed. */
    void flash(const Str &k)
    {
        auto i = caps.find(k);
        if (i == caps.end() || !gtk_widget_get_mapped(i->second)) return;
        gtk_widget_set_state_flags(i->second, GTK_STATE_FLAG_ACTIVE, false);
        after(110, [b = Ref<GtkWidget>(i->second)] { gtk_widget_unset_state_flags(b, GTK_STATE_FLAG_ACTIVE); });
    }

    bool key(GdkEventKey *ev)
    {
        static const std::map<Str, Str> named = { { "Return", "=" }, { "KP_Enter", "=" }, { "Escape", "C" }, { "Delete", "C" }, { "KP_Decimal", "." }, { "KP_Separator", "." } };
        static const std::map<Str, Str> typed = { { "*", "×" }, { "/", "÷" }, { "-", "−" }, { ",", "." }, { "^", "xʸ" }, { "!", "x!" }, { "p", "π" } };
        if (ev->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK)) return false;
        Str n = key_name(ev->keyval), k = utf8(gdk_keyval_to_unicode(ev->keyval));
        if (auto i = named.find(n); i != named.end()) k = i->second;
        else if (auto j = typed.find(k); j != typed.end()) k = j->second;
        if (n == "BackSpace") { e.back(); set_label(lcd, pretty(e.text)); return true; }
        for (auto *x : { "%", "(", ")", "=", ".", "+", "C", "π", "x!" }) if (k == x) { push(k); flash(k); return true; }
        if (calc::is_operator(k) || calc::is_digit(k)) { push(k); flash(k); return true; }
        return false;
    }

    void act_copy() override { copy_text(e.text); }
    void act_paste() override
    {
        Keep<Calc> me(this);
        Str t = clipboard_text();
        if (gone) return;
        Decimal d;
        try { d = Decimal::parse(swap_all(swap_all(strip(t), ",", ""), " ", "")); if (!d.finite()) throw Decimal::Error("not a number"); }
        catch (const Decimal::Error &) { gtk_widget_error_bell(widget()); return; }
        e.show(d); set_label(lcd, pretty(e.text));
    }
};

struct Calculator : App {
    Calculator() { ident = "org.cheetah.Calculator"; name = "Calculator"; icon = "cheetah-calculator"; blurb = "Adds things up."; help_topic = "apps"; create(G_APPLICATION_HANDLES_COMMAND_LINE); }

    Items menus() override
    {
        return { { "File", Items{ { "New", "app.new", "<Primary>n" }, { "Close", "win.close", "<Primary>w" } } }, { "Edit", Items{ { "Copy", "win.copy", "<Primary>c" }, { "Paste", "win.paste", "<Primary>v" } } },
                 { "View", Items{ { "Scientific", "win.scientific", "<Primary>2" }, { "Paper Tape", "win.tape", "<Primary>t" }, nullptr, { "Angles in Degrees", "win.degrees" } } }, WINDOW, HELP };
    }
    void actions() override { act("new", [this] { fresh(); }); }
    void fresh() { (new Calc(this))->present(); }
    int command_line(GApplicationCommandLine *, const Strs &args) override
    {
        if (has(args, "--new-window") || windows().empty()) fresh(); else gtk_window_present(windows()[0]);
        return 0;
    }
};

PROGRAM(Calculator)
