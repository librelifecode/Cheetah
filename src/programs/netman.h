/* NetworkManager through nmcli.  As cheetah/netman.py, which the menu bar uses. */
#pragma once
#include "ui.h"

namespace netman {
using Ran = std::function<void(int, Str, Str)>;
bool have();
Strs split_terse(const Str &line);                  // nmcli -t writes ':' as '\:'
Vec<Strs> rows(const Str &out, size_t n);
void change(const Strs &argv, Ran done = nullptr, const Str &input = "");       // anything that alters the network; test sessions only report it
void devices(std::function<void(Vec<Strs>)> done);
void radio(std::function<void(bool)> done);
struct Net { Str name; bool used; int signal; Str security; };
void networks(std::function<void(Vec<Net>)> done, bool rescan = false);         // the strongest station of each name, the current one first
Str bars(int signal);
void join(GtkWindow *parent, const Str &ssid, const Str &security, std::function<void(Str)> done);      // done("") or done(problem)
}
