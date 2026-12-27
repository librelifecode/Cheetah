/* The encodings of text files: see textcode.h. */
#include "textcode.h"

static const struct { View bom; const char *enc; } BOMS[] = { { "\xef\xbb\xbf", "utf-8-sig" }, { "\xff\xfe", "utf-16" }, { "\xfe\xff", "utf-16" } };
bool has_bom(View data) { for (auto &b : BOMS) if (data.starts_with(b.bom)) return true; return false; }

/* UTF-8 without a mistake in it.  GLib counts a zero as one, which it is not. */
static bool good(View s)
{
    const char *p = s.data(), *end = p + s.size(), *bad;
    while (p < end && !g_utf8_validate_len(p, end - p, &bad)) { if (*bad) return false; p = bad + 1; }
    return true;
}

static bool from_utf16(View s, Str &out)
{
    bool big = s[0] == '\xfe';
    auto unit = [&](size_t i) { unsigned a = (unsigned char)s[i], b = (unsigned char)s[i + 1]; return big ? a << 8 | b : b << 8 | a; };
    if (s.size() % 2) return false;
    for (size_t i = 2; i < s.size(); i += 2) {
        gunichar c = unit(i);
        if (c >= 0xdc00 && c < 0xe000) return false;
        if (c >= 0xd800 && c < 0xdc00) {
            if (i + 3 >= s.size()) return false;
            gunichar d = unit(i += 2);
            if (d < 0xdc00 || d >= 0xe000) return false;
            c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00);
        }
        if (c) out += utf8(c); else out += '\0';
    }
    return true;
}

static size_t count(View s, View part) { size_t n = 0; for (size_t i = 0; (i = s.find(part, i)) != View::npos; i += part.size()) n++; return n; }

Decoded decode_text(View data)
{
    Decoded d;
    for (auto &b : BOMS) if (data.starts_with(b.bom)) {
        if (b.bom.size() == 3) { if (good(data.substr(3))) { d.text = data.substr(3); d.enc = b.enc; } }
        else { Str t; if (from_utf16(data, t)) { d.text = std::move(t); d.enc = b.enc; } }
        break;
    }
    if (d.enc.empty()) {
        if (good(data)) { d.text = data; d.enc = "utf-8"; }
        else { for (unsigned char c : data) if (c < 0x80) d.text += (char)c; else { d.text += (char)(0xc0 | c >> 6); d.text += (char)(0x80 | (c & 0x3f)); } d.enc = "latin-1"; }
    }
    size_t crlf = count(d.text, "\r\n");
    d.eol = crlf && crlf > count(d.text, "\n") / 2. ? "\r\n" : "\n";
    if (d.eol != "\n") d.text = swap_all(d.text, "\r\n", "\n");
    return d;
}

std::optional<Str> encode_text(View text, View enc)
{
    if (enc == "utf-8") return Str(text);
    if (enc == "utf-8-sig") return "\xef\xbb\xbf" + Str(text);
    Str out;
    if (enc == "latin-1") {
        for (auto c : chars(text)) { if (c > 0xff) return {}; out += (char)c; }
        return out;
    }
    out = "\xff\xfe";
    auto put = [&](unsigned u) { out += (char)(u & 0xff); out += (char)(u >> 8); };
    for (auto c : chars(text)) if (c < 0x10000) put(c); else { put(0xd800 + ((c - 0x10000) >> 10)); put(0xdc00 + ((c - 0x10000) & 0x3ff)); }
    return out;
}
