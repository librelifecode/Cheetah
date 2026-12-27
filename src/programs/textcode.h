/* What the bytes of a text file mean: their encoding and their line ending.  For TextEdit and Quick Look. */
#pragma once
#include "base.h"

struct Decoded { Str text, enc, eol; };                     // enc is utf-8, utf-8-sig, utf-16 or latin-1
Decoded decode_text(View data);                             // every byte survives a round trip
std::optional<Str> encode_text(View text, View enc);        // nothing if the encoding lacks one of the characters
bool has_bom(View data);
