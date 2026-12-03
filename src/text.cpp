#include "text.h"
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <cstdint>

namespace {
// U+00A0..U+017F -> ASCII (Polish and other Latin letters without diacritics)
const char LATIN[] =
    " !cL$Y|S\"ca\"--r-o+23'uP.,1o\"424?AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTt"
    "TtUuUuUuUuUuUuWwYyYZzZzZzs";
// Bytes 0x80..0xFF
const char ISO2[] =
    "???????????????????????????????? A L$LSS\"SSTZ-ZZoa l'ls?,sstz zzRAAAALCCCEEEEIIDDNNOOOOxRUUUUYTsraaaalccceeeeiiddnnoooo/ruuuuyt ";
const char CP1250[] =
    "E?'?\".????S?STZZ?''\"\"?--?Ts?stzz ? L$A|S\"cS\"--rZo+ l'uP.,as\"L lzRAAAALCCCEEEEIIDDNNOOOOxRUUUUYTsraaaalccceeeeiiddnnoooo/ruuuuyt ";

char cpToAscii(uint32_t cp) {
    if (cp == '\t' || cp == '\n' || cp == '\r') return (char)cp;
    if (cp < 0x20) return 0;
    if (cp < 0x7F) return (char)cp;
    if (cp >= 0xA0 && cp < 0x180) return LATIN[cp - 0xA0];
    switch (cp) {
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: return '\'';
    case 0x201C: case 0x201D: case 0x201E: case 0x2033: return '"';
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return '-';
    case 0x2022: case 0x00B7: return '*';
    case 0x20AC: return 'E';
    case 0x2026: return '.';
    case 0x200B: case 0x200C: case 0x200D: case 0xFEFF: case 0x00AD: return 0;
    }
    if (cp >= 0x2000) return 0;              // symbols, emoji, variation selectors - dropped
    return '?';
}

int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
}

namespace Text {

std::string lower(std::string s) { for (auto& c : s) c = tolower((unsigned char)c); return s; }

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::string toAscii(const std::string& in, const std::string& charsetIn) {
    std::string cs = lower(charsetIn), out;
    out.reserve(in.size());
    bool utf8 = cs.empty() || cs.find("utf") != std::string::npos;
    const char* table = nullptr;
    if (cs.find("8859-2") != std::string::npos || cs.find("latin2") != std::string::npos) table = ISO2;
    else if (cs.find("1250") != std::string::npos) table = CP1250;
    else if (cs.find("8859-1") != std::string::npos || cs.find("1252") != std::string::npos ||
             cs.find("latin1") != std::string::npos) table = nullptr, utf8 = false;
    if (!utf8) {
        for (unsigned char c : in) {
            char a;
            if (c < 0x80) a = cpToAscii(c);
            else if (table) a = table[c - 0x80];
            else a = c >= 0xA0 ? LATIN[c - 0xA0] : '?';
            if (a) out += a;
        }
        return out;
    }
    for (size_t i = 0; i < in.size();) {
        unsigned char c = in[i];
        uint32_t cp; int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
        else { i++; out += '?'; continue; }
        if (i + n > in.size()) break;
        bool ok = true;
        for (int k = 1; k < n; k++) {
            unsigned char cc = in[i + k];
            if ((cc & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!ok) { out += '?'; i++; continue; }
        i += n;
        if (n == 4) continue;                 // emoji and other characters outside the BMP - dropped
        char a = cpToAscii(cp);
        if (a) out += a;
    }
    return out;
}

std::string base64Decode(const std::string& in) {
    std::string out;
    uint32_t buf = 0; int bits = 0;
    for (unsigned char c : in) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else if (c == '=') break;
        else continue;
        buf = (buf << 6) | v; bits += 6;
        if (bits >= 8) { bits -= 8; out += (char)((buf >> bits) & 0xFF); }
    }
    return out;
}

std::string qpDecode(const std::string& in, bool header) {
    std::string out;
    for (size_t i = 0; i < in.size(); i++) {
        char c = in[i];
        if (header && c == '_') { out += ' '; continue; }
        if (c == '=' && i + 1 < in.size()) {
            if (in[i + 1] == '\r' || in[i + 1] == '\n') {          // soft line break
                i++;
                if (in[i] == '\r' && i + 1 < in.size() && in[i + 1] == '\n') i++;
                continue;
            }
            if (i + 2 < in.size()) {
                int h = hexv(in[i + 1]), l = hexv(in[i + 2]);
                if (h >= 0 && l >= 0) { out += (char)(h * 16 + l); i += 2; continue; }
            }
        }
        out += c;
    }
    return out;
}

std::string decodeHeader(const std::string& in) {
    std::string out;
    size_t i = 0;
    bool lastEncoded = false;
    while (i < in.size()) {
        size_t s = in.find("=?", i);
        if (s == std::string::npos) { out += toAscii(in.substr(i), "utf-8"); break; }
        size_t q1 = in.find('?', s + 2);
        size_t q2 = q1 == std::string::npos ? q1 : in.find('?', q1 + 1);
        size_t e = q2 == std::string::npos ? q2 : in.find("?=", q2 + 1);
        if (e == std::string::npos) { out += toAscii(in.substr(i), "utf-8"); break; }
        std::string between = in.substr(i, s - i);
        if (!(lastEncoded && trim(between).empty())) out += toAscii(between, "utf-8");
        std::string cs = in.substr(s + 2, q1 - s - 2);
        char enc = toupper((unsigned char)in[q1 + 1]);
        std::string data = in.substr(q2 + 1, e - q2 - 1);
        std::string raw = enc == 'B' ? base64Decode(data) : qpDecode(data, true);
        size_t star = cs.find('*');                              // charset*language
        if (star != std::string::npos) cs = cs.substr(0, star);
        out += toAscii(raw, cs);
        lastEncoded = true;
        i = e + 2;
    }
    return out;
}

std::string htmlToText(const std::string& in) {
    std::string out;
    size_t i = 0, n = in.size();
    while (i < n) {
        char c = in[i];
        if (c == '<') {
            size_t e = in.find('>', i);
            if (e == std::string::npos) break;
            std::string tag = lower(in.substr(i + 1, e - i - 1));
            std::string name;
            for (char t : tag) { if (isalnum((unsigned char)t) || t == '/' || t == '!') name += t; else break; }
            if (name == "style" || name == "script" || name == "head") {
                size_t end = lower(in.substr(e, std::string::npos)).find("</" + name);
                i = end == std::string::npos ? n : e + end;
                size_t e2 = in.find('>', i);
                i = e2 == std::string::npos ? n : e2 + 1;
                continue;
            }
            if (name == "br" || name == "br/" || name == "p" || name == "/p" || name == "div" || name == "/div" ||
                name == "tr" || name == "/tr" || name == "li" || name == "h1" || name == "h2" || name == "h3" ||
                name == "/h1" || name == "/h2" || name == "/h3" || name == "/table" || name == "hr") {
                out += '\n';
                if (name == "li") out += "* ";
                if (name == "hr") out += "----------\n";
            } else if (name == "td" || name == "/td") out += ' ';
            i = e + 1;
            continue;
        }
        if (c == '&') {
            size_t e = in.find(';', i);
            if (e != std::string::npos && e - i < 10) {
                std::string ent = lower(in.substr(i + 1, e - i - 1));
                std::string rep;
                if (ent == "amp") rep = "&";
                else if (ent == "lt") rep = "<";
                else if (ent == "gt") rep = ">";
                else if (ent == "quot") rep = "\"";
                else if (ent == "apos") rep = "'";
                else if (ent == "nbsp") rep = " ";
                else if (!ent.empty() && ent[0] == '#') {
                    long cp = ent.size() > 1 && (ent[1] == 'x') ? strtol(ent.c_str() + 2, nullptr, 16) : atol(ent.c_str() + 1);
                    char a = cp > 0 ? cpToAscii((uint32_t)cp) : 0;
                    if (a) rep = std::string(1, a);
                } else rep = "?";
                out += rep;
                i = e + 1;
                continue;
            }
        }
        if (c == '\r' || c == '\n' || c == '\t') { if (out.empty() || out.back() != ' ') out += ' '; i++; continue; }
        out += c;
        i++;
    }
    return out;
}

std::string wrap(const std::string& in, size_t width) {
    std::string out, lineBuf;
    int blank = 0;
    size_t pos = 0;
    while (pos <= in.size()) {
        size_t nl = in.find('\n', pos);
        if (nl == std::string::npos) nl = in.size();
        std::string line = in.substr(pos, nl - pos);
        pos = nl + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) { if (++blank <= 1) out += "\r\n"; continue; }
        blank = 0;
        while (line.size() > width) {
            size_t cut = line.rfind(' ', width);
            if (cut == std::string::npos || cut < width / 2) cut = width;
            out += line.substr(0, cut) + "\r\n";
            line = line.substr(cut);
            size_t a = line.find_first_not_of(' ');
            line = a == std::string::npos ? "" : line.substr(a);
        }
        if (!line.empty()) out += line + "\r\n";
        if (pos > in.size()) break;
    }
    return out;
}
}
