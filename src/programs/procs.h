/* What /proc says of the processes and the computer.  As the first part of cheetah/apps/processviewer.py. */
#pragma once
#include "base.h"

struct Total { int64_t now, idle; };
Total total_time();
struct Memory { int64_t total, used, swap, swap_used; };
Memory mem();

struct Proc {
    int pid = 0;
    unsigned uid = 0;
    Str user, name, comm, state, cmd;
    int64_t ticks = 0, rss = 0, start = 0;
    int ppid = 0, nice = 0, threads = 0, seen = 0;
    double cpu = 0;
    /* was: the same process a moment ago.  What seldom changes is taken from there, for there are hundreds of them.  Throws if it is gone. */
    explicit Proc(int pid, const Proc *was = nullptr);
};
