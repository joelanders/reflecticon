// The H3000's factory programs, read from the effect ROMs' record chains: what the OS's record finder
// ($8934/$8998, eventide-h3000 notes 2026-12-17-2330-host-memory-map) walks when a program is loaded.
//
// Each 16 KB page that holds records starts AA55 0008 F900 0000, then records [id:16][len:16][body] (len
// counts the 4-byte header) up to an id of FFFF. An algorithm's header is id (64 + n - 100) << 8, its
// name at +10 (20 characters); a preset is C8xx-CAxx, program 200 * (hi - C7) + lo, its algorithm at +8 and
// its name at +10 (16 characters).
#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace h3000 {

struct Program {
    int number = 0;
    std::string name;   // as the ROM spells it, trailing blanks dropped
    int algorithm = 0;  // the algorithm (100-1xx) it runs
};

inline std::string rom_text(const uint8_t* p, size_t n) {
    std::string s;
    for (size_t i = 0; i < n && p[i]; i++) {
        const uint8_t c = p[i];
        // the LCD's A00 set: printable ASCII as is; the few others the names use shown as the nearest letter
        s += c >= 0x20 && c < 0x7F ? char(c) : '?';
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// Every program in the effect ROMs, by number.
inline std::vector<Program> list_programs(const std::vector<const std::vector<uint8_t>*>& roms) {
    std::map<int, Program> out;
    for (const auto* rom : roms) {
        if (!rom) continue;
        const auto& d = *rom;
        for (size_t base = 0; base + 8 <= d.size(); base += 0x4000) {
            if (d[base] != 0xAA || d[base + 1] != 0x55) continue;
            size_t o = base + 8;
            while (o + 4 <= d.size()) {
                const int id = d[o] << 8 | d[o + 1], len = d[o + 2] << 8 | d[o + 3];
                if (id == 0xFFFF || len < 4) break;
                const int hi = id >> 8, lo = id & 0xFF;
                if (hi >= 0xC8 && hi <= 0xCA && o + 26 <= d.size()) {
                    Program p;
                    p.number = 200 * (hi - 0xC7) + lo;
                    p.algorithm = 100 + d[o + 8] - 0x64;
                    p.name = rom_text(&d[o + 10], 16);
                    out[p.number] = p;
                } else if (lo == 0 && hi >= 0x64 && hi <= 0x7F && o + 30 <= d.size()) {
                    Program p;
                    p.number = 100 + hi - 0x64;
                    p.algorithm = p.number;
                    p.name = rom_text(&d[o + 10], 20);
                    out[p.number] = p;
                }
                o += size_t(len);
            }
        }
    }
    std::vector<Program> v;
    for (auto& [n, p] : out) v.push_back(p);
    return v;
}

}  // namespace h3000
