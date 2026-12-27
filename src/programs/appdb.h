/* Installed applications: which windows belong to which, and how to start them.  As cheetah/appdb.py. */
#pragma once
#include "ui.h"

namespace appdb {
using Entry = Ref<GAppInfo>;
struct Group { Str name, icon; Vec<Entry> apps; };

extern const Strs UTILITIES;
Str category(GAppInfo *a);                          // "Utilities", "Games" or "": where a program goes in Launchpad and the Applications folder
Str base(const Str &id);                            // without .desktop
/* what an application says of itself, "" for nothing */
Str id_of(GAppInfo *a);
Str name_of(GAppInfo *a);
Str executable_of(GAppInfo *a);
Str categories_of(GAppInfo *a);
Str generic_name_of(GAppInfo *a);
Strs keywords_of(GAppInfo *a);

struct AppDB {
    AppDB();
    void reload();
    void load();
    int listen(std::function<void()> fn);           // called after the programs changed; the number is for unlisten()
    void unlisten(int id);
    Vec<Entry> visible() const;                     // by name
    Vec<Group> categories() const;                  // empty groups left out
    GAppInfo *get(const Str &id) const;             // with or without .desktop; NULL if there is none. Keep it in an Entry: the list is made anew when programs come and go
    GAppInfo *match(const Str &res_class, const Str &res_name = "") const;
    Vec<Entry> search(const Str &text) const;
    Vec<std::pair<Str, Entry>> by_id;               // in the order GIO has them
private:
    std::map<Str, size_t> ids;
    std::map<Str, Entry> by_class;
    Vec<std::pair<int, std::function<void()>>> listeners;
    int last = 0;
    Ref<GAppInfoMonitor> monitor;
};
AppDB &db();

bool launch(GAppInfo *a, const Strs &files = {});   // paths or addresses; with startup notification, and remembered as recent
bool launch_uris(GAppInfo *a, const Strs &uris);
Str window_action(const Strs &actions);             // which of a program's own actions makes another window, "" for none
Str window_action(GAppInfo *a);
bool new_window(GAppInfo *a);                       // by the program's own menu, or else by starting it once more
Vec<Entry> recent();
void remember(const Str &id);
Entry default_for(View kind);                       // "web", "mail" or "terminal"; NULL if there is none
Strs initial_dock();
}
