/* TextEdit: the encodings and line endings of text files. */
#include "check.h"
#include "../../src/programs/textcode.h"

static void row(View data, const Str &text, const Str &enc, const Str &eol = "\n")
{
    Decoded d = decode_text(data);
    SAME(d.text, text); SAME(d.enc, enc); SAME(d.eol, eol);
}
TEST(which_encoding)
{
    row("", "", "utf-8"); row("caf\xc3\xa9\n", "café\n", "utf-8"); row("caf\xe9\n", "café\n", "latin-1");
    row("\xef\xbb\xbfone", "one", "utf-8-sig");
    row(View("\xff\xfe" "a\0\x3d\xd8\0\xde", 8), "a😀", "utf-16"); row(View("\xfe\xff\0a\xd8\x3d\xde\0", 8), "a😀", "utf-16");
    row("\xff\xfe" "a", "ÿþa", "latin-1");                               // half a character is missing
    row(View("a\0b", 3), Str("a\0b", 3), "utf-8");
}
TEST(line_endings)
{
    row("a\r\nb\r\n", "a\nb\n", "utf-8", "\r\n"); row("a\r\nb\nc\n", "a\r\nb\nc\n", "utf-8");      // most lines decide
    row("a\rb", "a\rb", "utf-8");
}
TEST(every_byte_survives)
{
    for (View v : { View("caf\xe9 \x80\xff"), View("\xef\xbb\xbfone\n"), View("na\xc3\xafve"), View("\xff\xfe" "a\0\x3d\xd8\0\xde", 8) }) { Decoded d = decode_text(v); SAME(*encode_text(d.text, d.enc), Str(v)); }
    CHECK(!encode_text("中", "latin-1"));
}
TESTS
