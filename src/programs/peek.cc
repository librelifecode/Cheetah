/* A short look inside an archive: see peek.h. */
#include "peek.h"
#include "archives.h"

static const size_t SHOWN = 14;

GtkWidget *archive_peek(const Str &path, int width)
{
    GtkWidget *head = label("Looking inside…", "aqua-small", { .x = 0 }), *names = vbox({}, { .spacing = 1 });
    GtkWidget *more = button("Show Contents…", [path] { spawn({ "cheetah-expander", "--show", path }); });
    GtkWidget *box = vbox({ head, names, more }, { .spacing = 5 });
    gtk_widget_set_size_request(box, width, -1);
    thread([path, head = Ref<GtkWidget>(head), names = Ref<GtkWidget>(names)]() mutable {
        auto found = std::make_shared<archives::Entries>();
        Str err;
        try { *found = archives::list_entries(path); }
        catch (const archives::NeedPassword &) { err = "The list of contents is protected by a password."; }
        catch (const std::exception &e) { err = e.what(); if (err.empty()) err = "?"; }
        idle([found, err, head = std::move(head), names = std::move(names)] {
            if (!err.empty()) { set_label(head, cut(err, 0, 200)); gtk_label_set_line_wrap(GTK_LABEL(head.p), true); return; }
            auto s = archives::summary(*found);
            set_label(head, fmt("Contains %d file%s, %s%s", s.files, s.files == 1 ? "" : "s", human_size((double)s.bytes), s.locked ? " (locked)" : ""));
            archives::Entries top;
            for (auto &e : *found) if (!has(e.name, "/")) top.push_back(e);
            std::stable_sort(top.begin(), top.end(), [](auto &a, auto &b) { return std::pair(!a.is_dir, fold(a.name)) < std::pair(!b.is_dir, fold(b.name)); });
            for (size_t n = 0; n < top.size() && n < SHOWN; n++) pack(names, label((top[n].is_dir ? "▸ " : "   ") + top[n].name, "aqua-small", { .x = 0, .max = 34, .ellipsize = PANGO_ELLIPSIZE_MIDDLE }));
            if (top.size() > SHOWN) pack(names, label(fmt("   and %d more…", top.size() - SHOWN), "aqua-small dim-label", { .x = 0 }));
            gtk_widget_show_all(names);
        });
    });
    return box;
}
