#pragma once
#include <string>

// Converting e-mail text to plain ASCII for the HP 200LX screen.
namespace Text {
// Converts text in a given charset (utf-8, iso-8859-2, windows-1250, iso-8859-1...) to ASCII.
std::string toAscii(const std::string& in, const std::string& charset);
std::string base64Decode(const std::string& in);
std::string qpDecode(const std::string& in, bool header = false);
// RFC 2047 encoded header (=?utf-8?B?...?=) -> ASCII.
std::string decodeHeader(const std::string& in);
// HTML -> plain text.
std::string htmlToText(const std::string& in);
// Wraps lines to the given width (CR LF line endings).
std::string wrap(const std::string& in, size_t width);
std::string lower(std::string s);
std::string trim(const std::string& s);
}
