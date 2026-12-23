// The HD44780's A00 character set (the H3000's LCD, Hitachi's data sheet, ROM code A00) as UTF-8: codes
// 0x20-0x7D as ASCII but 0x5C, the upper half as the chip draws it (Japanese katakana, then Greek and
// mathematical signs). Codes 0x00-0x0F are the CGRAM glyphs (board.cpp); 0x10-0x1F and 0x80-0x9F draw nothing.
#pragma once
#include <cstdint>
#include <string>

namespace h3000 {

inline std::string utf8_of(uint32_t c) {
    std::string s;
    if (c < 0x80) s += char(c);
    else if (c < 0x800) s += char(0xC0 | (c >> 6)), s += char(0x80 | (c & 0x3F));
    else if (c < 0x10000) s += char(0xE0 | (c >> 12)), s += char(0x80 | ((c >> 6) & 0x3F)), s += char(0x80 | (c & 0x3F));
    else s += char(0xF0 | (c >> 18)), s += char(0x80 | ((c >> 12) & 0x3F)), s += char(0x80 | ((c >> 6) & 0x3F)), s += char(0x80 | (c & 0x3F));
    return s;
}

// the code point the LCD draws for c (0x20 and up; 0 where it draws nothing)
inline uint32_t a00_codepoint(uint8_t c) {
    static const char16_t upper[96] = {
        // A0-AF: blank, then punctuation and small katakana
        u' ', u'｡', u'｢', u'｣', u'､', u'･', u'ｦ', u'ｧ', u'ｨ', u'ｩ', u'ｪ', u'ｫ', u'ｬ', u'ｭ', u'ｮ', u'ｯ',
        // B0-DF: katakana, the voicing marks
        u'ｰ', u'ｱ', u'ｲ', u'ｳ', u'ｴ', u'ｵ', u'ｶ', u'ｷ', u'ｸ', u'ｹ', u'ｺ', u'ｻ', u'ｼ', u'ｽ', u'ｾ', u'ｿ',
        u'ﾀ', u'ﾁ', u'ﾂ', u'ﾃ', u'ﾄ', u'ﾅ', u'ﾆ', u'ﾇ', u'ﾈ', u'ﾉ', u'ﾊ', u'ﾋ', u'ﾌ', u'ﾍ', u'ﾎ', u'ﾏ',
        u'ﾐ', u'ﾑ', u'ﾒ', u'ﾓ', u'ﾔ', u'ﾕ', u'ﾖ', u'ﾗ', u'ﾘ', u'ﾙ', u'ﾚ', u'ﾛ', u'ﾜ', u'ﾝ', u'ﾞ', u'°',
        // E0-FF: Greek and mathematical signs (E9 and F8 in a00_utf8)
        u'α', u'ä', u'β', u'ε', u'μ', u'σ', u'ρ', u'g', u'√', u'¹', u'j', u'ˣ', u'¢', u'£', u'ñ', u'ö',
        u'p', u'q', u'θ', u'∞', u'Ω', u'ü', u'Σ', u'π', u'x', u'y', u'千', u'万', u'円', u'÷', u' ', u'█',
    };
    if (c == 0x5C) return 0xA5;   // ¥
    if (c == 0x7E) return 0x2192; // →
    if (c == 0x7F) return 0x2190; // ←
    if (c >= 0x20 && c < 0x7E) return c;
    if (c >= 0xA0) return upper[c - 0xA0];
    return 0;
}

inline std::string a00_utf8(uint8_t c) {
    if (c == 0xE9) return "\u207B\u00B9";   // ⁻¹
    if (c == 0xF8) return "x\u0304";         // x̄
    const uint32_t u = a00_codepoint(c);
    return u ? utf8_of(u) : std::string(" ");
}

}  // namespace h3000
