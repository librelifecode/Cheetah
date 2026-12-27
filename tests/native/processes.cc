/* What Process Viewer reads.  As Processes in tests/test_programs.py. */
#include "check.h"
#include "../../src/programs/procs.h"
#include <unistd.h>

TEST(a_second_look_agrees_with_the_first)
{
    Proc a(getpid()), b(getpid(), &a), c(getpid(), &b);
    for (auto *p : { &b, &c }) { SAME(p->name, a.name); SAME(p->cmd, a.cmd); SAME(p->user, a.user); SAME(p->uid, a.uid); SAME(p->start, a.start); }
    CHECK(!a.cmd.empty()); CHECK(a.rss > 0); THROWS(Proc(0));
}
TEST(the_computer) { Memory m = mem(); CHECK(m.total > 0 && m.used > 0 && m.used < m.total); Total t = total_time(); CHECK(t.now > t.idle && t.idle > 0); }
TESTS
