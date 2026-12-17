#pragma once
#include <string>
#include <cstdint>
#include <cctype>

// Makes an HTML page pure ASCII by escaping every non-ASCII character in the form its context needs:
// &#x..; in markup, \uXXXX in <script>, \XXXX in <style>. The page then shows the same text whatever encoding
// the web view assumes. Needed on Linux: WebKitGTK ignores the Content-Type JUCE sends for its resources and
// decodes them as windows-1252, which turns "·" into "Â·" and "▶" into "â–¶".
namespace mg
{
inline std::string asciiHtml (const std::string& in)
{
    std::string out; out.reserve (in.size() + in.size() / 16);
    enum { markup, script, style } ctx = markup;
    auto lower = [&] (size_t i, const char* tag) {
        for (size_t k = 0; tag[k]; ++k)
            if (i + k >= in.size() || std::tolower ((unsigned char) in[i + k]) != tag[k]) return false;
        return true;
    };
    auto hex = [] (uint32_t v, int digits) { static const char* h = "0123456789ABCDEF"; std::string s;
        for (int d = digits - 1; d >= 0; --d) s += h[(v >> (4 * d)) & 15]; return s; };
    for (size_t i = 0; i < in.size();)
    {
        const unsigned char c = (unsigned char) in[i];
        if (c < 0x80)
        {
            if (c == '<')
            {
                if (ctx == markup && lower (i, "<script")) ctx = script;
                else if (ctx == markup && lower (i, "<style")) ctx = style;
                else if (ctx == script && lower (i, "</script")) ctx = markup;
                else if (ctx == style && lower (i, "</style")) ctx = markup;
            }
            out += (char) c; ++i; continue;
        }
        int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        uint32_t cp = n == 4 ? c & 7 : n == 3 ? c & 15 : n == 2 ? c & 31 : 0xFFFD;
        for (int k = 1; k < n; ++k) cp = i + k < in.size() ? (cp << 6) | ((unsigned char) in[i + k] & 63) : 0xFFFD;
        i += (size_t) n;
        if (ctx == markup) out += "&#x" + hex (cp, cp > 0xFFFF ? 5 : 4) + ";";
        else if (ctx == style) out += "\\" + hex (cp, 6);
        else if (cp > 0xFFFF) { cp -= 0x10000; out += "\\u" + hex (0xD800 + (cp >> 10), 4) + "\\u" + hex (0xDC00 + (cp & 0x3FF), 4); }
        else out += "\\u" + hex (cp, 4);
    }
    return out;
}
} // namespace mg
