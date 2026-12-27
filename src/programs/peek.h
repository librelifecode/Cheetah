/* A short look inside an archive, for the column view's preview, Show Info and Quick Look. */
#pragma once
#include "ui.h"

GtkWidget *archive_peek(const Str &path, int width = 230);  // a box that fills itself with the first names in the archive
