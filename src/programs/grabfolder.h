/* Where Grab puts what it takes.  System Preferences shows it, and needs nothing else of Grab. */
#pragma once
#include "base.h"

Str folder_for(const Str &what = "Picture");                // or "Movie"
void tidy_shots_folder();                                 // the old screenshots folder becomes Screenshots
