/* The accent colours, for the window manager and the lock screen.
 * The same as in cheetah/accents.py, which a test makes sure of. */
#pragma once
#include <string.h>

typedef struct { const char *name, *theme; double light[3], deep[3]; } Accent;

static const Accent accents[] = {
    { "blue", "Cheetah", { 0.550, 0.750, 0.970 }, { 0.250, 0.520, 0.900 } },
    { "purple", "Cheetah-Purple", { 0.762, 0.652, 0.927 }, { 0.604, 0.420, 0.878 } },
    { "pink", "Cheetah-Pink", { 0.946, 0.671, 0.809 }, { 0.910, 0.451, 0.682 } },
    { "red", "Cheetah-Red", { 0.946, 0.626, 0.612 }, { 0.910, 0.376, 0.353 } },
    { "orange", "Cheetah-Orange", { 0.965, 0.741, 0.536 }, { 0.941, 0.569, 0.227 } },
    { "green", "Cheetah-Green", { 0.624, 0.833, 0.588 }, { 0.373, 0.722, 0.314 } },
    { "teal", "Cheetah-Teal", { 0.525, 0.809, 0.833 }, { 0.208, 0.682, 0.722 } },
    { "graphite", "Cheetah-Graphite", { 0.620, 0.660, 0.730 }, { 0.450, 0.500, 0.580 } },
};

static inline const Accent *accent_find(const char *name)          /* blue, if there is none of that name */
{
    for (unsigned i = 0; name && i < sizeof accents / sizeof *accents; i++) if (!strcmp(accents[i].name, name)) return &accents[i];
    return &accents[0];
}
