// <machine>_params: a machine's parameter table, as saved sessions, presets and host automation see it, against
// the snapshot committed in its folder (<machine>/tests/params.snapshot). Needs no ROMs: kit::Info is static
// data. Built and run by ctest for every machine folder (shared/machines.cmake), on every pull request.
//
//   <machine>_params                    compare; exit 0 = the table is the snapshot's, and keeps the rules below
//   <machine>_params --update           rewrite the snapshot, if every change keeps old sessions working
//   <machine>_params --update --break   rewrite it whatever changed (say why in the pull request)
//
// What breaks a user's saved work, and so fails unless accepted with --break:
//   - state_tag changes (the plugin reads saved state only under it), or settings_name (the remembered ROMs);
//   - a parameter removed, moved or renamed: presets set parameters by index, saved state and hosts' automation
//     by id;
//   - a parameter's kind or range changes: hosts keep automation as 0..1 of the range, so every automated
//     value would move;
//   - a Choice loses names or reorders them: saved state holds the index;
//   - tempo sync taken off a parameter (its <id>Sync host parameter goes), the kit's Mix taken away (own_mix
//     set), or midi_input changed (the AU's type: hosts would see another plugin).
// What keeps it, but still needs the snapshot updated (so a pull request shows it): a parameter appended, names
// appended to a Choice (saved state keeps; automation recorded on it, 0..1 of the list, shifts), a Choice name
// renamed in place, a new default, tempo sync or soft added, the input count, the kit's Mix added.
//
// Also the table's own rules, which nothing else checks without ROMs: ids non-empty, without spaces, distinct
// (and from the kit's own "mix" and "<id>Sync"); def within [min, max]; a Choice's range is its names; every
// name Info::groups, pages, wide_groups, mix_group and units give exists.
#include "../core/machine.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#if !defined(KIT_MACHINE_NS) || !defined(KIT_MACHINE_ID) || !defined(KIT_SNAPSHOT)
#error "built by shared/machines.cmake, which defines KIT_MACHINE_NS, KIT_MACHINE_ID and KIT_SNAPSHOT"
#endif
namespace KIT_MACHINE_NS {
const kit::MachineType& machine_type();
}

namespace {

struct Row {
    int index = 0;
    std::string id, kind;
    float min = 0, max = 0, def = 0;
    bool sync = false, soft = false;
    std::vector<std::string> choices;
};

struct Table {
    std::map<std::string, std::string> head;   // state_tag, settings_name, inputs, own_mix, midi_input
    std::vector<Row> rows;
};

const char* const kHeads[] = {"state_tag", "settings_name", "inputs", "own_mix", "midi_input"};

// The shortest text that reads back as the same float, without an exponent where one is not needed (-60, not -6e+01).
std::string num(float v) {
    char b[32];
    for (bool exp : {false, true})
        for (int digits = 1; digits <= 9; digits++) {
            std::snprintf(b, sizeof b, "%.*g", digits, double(v));
            if (std::strtof(b, nullptr) == v && (exp || !std::strchr(b, 'e'))) return b;
        }
    return b;
}

const char* kind_name(kit::Param::Kind k) {
    switch (k) {
    case kit::Param::Int: return "Int";
    case kit::Param::Choice: return "Choice";
    case kit::Param::Bool: return "Bool";
    case kit::Param::Float: return "Float";
    }
    return "?";
}

Table from_info(const kit::Info& info) {
    Table t;
    t.head["state_tag"] = info.state_tag;
    t.head["settings_name"] = info.settings_name;
    t.head["inputs"] = std::to_string(info.inputs);
    t.head["own_mix"] = info.own_mix ? "yes" : "no";
    t.head["midi_input"] = info.midi_input ? "yes" : "no";
    for (size_t i = 0; i < info.params.size(); i++) {
        const auto& p = info.params[i];
        Row r;
        r.index = int(i), r.id = p.id, r.kind = kind_name(p.kind), r.min = p.min, r.max = p.max, r.def = p.def;
        r.sync = p.tempo_sync, r.soft = p.soft;
        if (p.kind == kit::Param::Choice) r.choices = p.choices;
        t.rows.push_back(r);
    }
    return t;
}

// Plain text, one parameter a line, a Choice's names one a line under it. Fields are spaces apart (no commas,
// so a long table never looks like a byte list to shared/tests/no_rom_bytes.py).
std::string write(const Table& t) {
    std::string s = "# " KIT_MACHINE_ID "'s parameter table as saved sessions, presets and host automation see it.\n"
                    "# Written by " KIT_MACHINE_ID "_params --update (shared/tests/param_snapshot.cpp, which says what may change).\n"
                    "# param INDEX ID KIND MIN MAX DEFAULT [sync] [soft]; a Choice's names follow it, one a line.\n";
    for (auto* h : kHeads) s += std::string(h) + " " + t.head.at(h) + "\n";
    for (auto& r : t.rows) {
        s += "param " + std::to_string(r.index) + " " + r.id + " " + r.kind + " " + num(r.min) + " " + num(r.max) + " " + num(r.def);
        if (r.sync) s += " sync";
        if (r.soft) s += " soft";
        s += "\n";
        for (size_t k = 0; k < r.choices.size(); k++) s += "  choice " + std::to_string(k) + " " + r.choices[k] + "\n";
    }
    return s;
}

bool read(const std::string& text, Table& t, std::string& err) {
    std::istringstream in(text);
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        n++;
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        std::string word;
        ls >> word;
        if (word == "param") {
            Row r;
            std::string min, max, def, flag;
            if (!(ls >> r.index >> r.id >> r.kind >> min >> max >> def) || r.index != int(t.rows.size())) {
                err = "line " + std::to_string(n) + ": not a param line in order";
                return false;
            }
            r.min = std::strtof(min.c_str(), nullptr), r.max = std::strtof(max.c_str(), nullptr), r.def = std::strtof(def.c_str(), nullptr);
            while (ls >> flag) {
                if (flag == "sync") r.sync = true;
                else if (flag == "soft") r.soft = true;
                else {
                    err = "line " + std::to_string(n) + ": unknown flag " + flag;
                    return false;
                }
            }
            t.rows.push_back(r);
        } else if (word == "choice") {
            size_t k = 0;
            if (t.rows.empty() || !(ls >> k) || k != t.rows.back().choices.size()) {
                err = "line " + std::to_string(n) + ": a choice out of place";
                return false;
            }
            std::string name;
            std::getline(ls, name);
            if (!name.empty() && name[0] == ' ') name.erase(0, 1);
            t.rows.back().choices.push_back(name);
        } else {
            std::string rest;
            std::getline(ls, rest);
            if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
            t.head[word] = rest;
        }
    }
    for (auto* h : kHeads)
        if (!t.head.count(h)) {
            err = std::string("no ") + h + " line";
            return false;
        }
    return true;
}

std::string describe(const Row& r) {
    std::string s = r.kind + " " + num(r.min) + ".." + num(r.max) + " default " + num(r.def);
    if (r.sync) s += ", sync";
    if (r.soft) s += ", soft";
    if (!r.choices.empty()) s += ", " + std::to_string(r.choices.size()) + " names";
    return s;
}

struct Change {
    bool breaks;
    std::string what;
};

// What changed from the snapshot `was` to the table `now`, each marked as breaking users' saved work or not.
std::vector<Change> compare(const Table& was, const Table& now) {
    std::vector<Change> c;
    auto add = [&](bool breaks, const std::string& what) { c.push_back({breaks, what}); };
    auto head = [&](const char* key, bool breaks, const char* why) {
        if (was.head.at(key) != now.head.at(key))
            add(breaks, std::string(key) + " \"" + was.head.at(key) + "\" -> \"" + now.head.at(key) + "\": " + why);
    };
    head("state_tag", true, "saved sessions are read only under the state_tag they were written with");
    head("settings_name", true, "every user's remembered ROM folder is kept under it");
    head("inputs", false, "the host's input mixed down, or not");
    if (was.head.at("own_mix") != now.head.at("own_mix"))
        add(now.head.at("own_mix") == "yes", now.head.at("own_mix") == "yes"
                ? "own_mix no -> yes: the kit's Mix host parameter (mix) goes, with sessions' and automation's values for it"
                : "own_mix yes -> no: the kit's Mix host parameter (mix) is added");
    head("midi_input", true, "the AU's type (aufx or aumf) follows it: hosts would see another plugin");

    std::map<std::string, int> now_at;
    for (auto& r : now.rows) now_at[r.id] = r.index;
    for (auto& o : was.rows) {
        const std::string at = "param " + std::to_string(o.index) + " " + o.id + ": ";
        auto it = now_at.find(o.id);
        if (it == now_at.end()) {
            add(true, at + "gone (saved sessions and automation hold it by id, presets by index)");
            continue;
        }
        if (it->second != o.index) {
            add(true, at + "moved to index " + std::to_string(it->second) + " (presets set parameters by index)");
            continue;
        }
        const Row& n = now.rows[size_t(it->second)];
        if (n.kind != o.kind) {
            add(true, at + "kind " + o.kind + " -> " + n.kind);
            continue;
        }
        if (o.kind == "Choice") {
            const auto& a = o.choices;
            const auto& b = n.choices;
            bool moved = false;   // an old name now at another place: a reorder or an insertion, not a rename
            for (size_t k = 0; k < a.size(); k++)
                if ((k >= b.size() || b[k] != a[k]) && std::find(b.begin(), b.end(), a[k]) != b.end()) moved = true;
            if (b.size() < a.size())
                add(true, at + std::to_string(a.size()) + " names -> " + std::to_string(b.size()) + " (saved state holds the index)");
            else if (moved)
                add(true, at + "names reordered or one put in before the end (saved state holds the index)");
            else {
                for (size_t k = 0; k < a.size(); k++)
                    if (a[k] != b[k]) add(false, at + "name " + std::to_string(k) + " \"" + a[k] + "\" -> \"" + b[k] + "\"");
                if (b.size() > a.size())
                    add(false, at + std::to_string(b.size() - a.size()) + " name(s) appended, from \"" + b[a.size()] +
                                   "\" (saved state keeps; automation recorded on it, kept as 0..1 of the list, shifts)");
            }
            if (n.min != o.min) add(true, at + "min " + num(o.min) + " -> " + num(n.min));
        } else if (n.min != o.min || n.max != o.max) {
            add(true, at + "range " + num(o.min) + ".." + num(o.max) + " -> " + num(n.min) + ".." + num(n.max) +
                          " (hosts keep automation as 0..1 of the range)");
        }
        if (n.def != o.def) add(false, at + "default " + num(o.def) + " -> " + num(n.def));
        if (o.sync && !n.sync) add(true, at + "tempo sync taken off: its host parameter " + o.id + "Sync goes");
        if (!o.sync && n.sync) add(false, at + "tempo sync added (a host parameter " + o.id + "Sync)");
        if (o.soft != n.soft) add(false, at + (n.soft ? "made soft" : "no longer soft"));
    }
    for (auto& n : now.rows)
        if (n.index >= int(was.rows.size()) && !std::any_of(was.rows.begin(), was.rows.end(), [&](const Row& o) { return o.id == n.id; }))
            add(false, "param " + std::to_string(n.index) + " " + n.id + ": appended (" + describe(n) + ")");
        else if (n.index < int(was.rows.size()) && was.rows[size_t(n.index)].id != n.id &&
                 !std::any_of(was.rows.begin(), was.rows.end(), [&](const Row& o) { return o.id == n.id; }))
            add(true, "param " + std::to_string(n.index) + " " + n.id + ": new, in the middle of the table (append new parameters)");
    return c;
}

// The table's own rules (no ROMs needed); each broken one is a line in `fails`.
void invariants(const kit::Info& info, std::vector<std::string>& fails) {
    auto fail = [&](const std::string& s) { fails.push_back(s); };
    if (info.state_tag.empty()) fail("state_tag is empty");
    if (info.settings_name.empty()) fail("settings_name is empty");
    if (info.inputs != 1 && info.inputs != 2) fail("inputs is " + std::to_string(info.inputs) + " (1 or 2)");
    std::map<std::string, int> ids;
    if (!info.own_mix) ids["mix"] = -1;   // the kit's own wet/dry
    std::set<std::string> groups;
    for (size_t i = 0; i < info.params.size(); i++) {
        const auto& p = info.params[i];
        const std::string at = "param " + std::to_string(i) + " " + (p.id.empty() ? "(no id)" : p.id) + ": ";
        if (p.id.empty()) fail(at + "empty id");
        if (p.id.find_first_of(" \t\r\n") != std::string::npos) fail(at + "a space in its id");
        for (const std::string& id : {p.id, p.tempo_sync ? p.id + "Sync" : std::string()}) {
            if (id.empty()) continue;
            auto [it, fresh] = ids.emplace(id, int(i));
            if (!fresh) fail(at + "host id " + id + " is " + (it->second < 0 ? "the kit's Mix" : "param " + std::to_string(it->second) + "'s"));
        }
        if (!(p.min <= p.max)) fail(at + "min " + num(p.min) + " above max " + num(p.max));
        if (!(p.def >= p.min && p.def <= p.max)) fail(at + "default " + num(p.def) + " outside " + num(p.min) + ".." + num(p.max));
        if (p.kind == kit::Param::Choice) {
            if (p.choices.empty()) fail(at + "a Choice with no names");
            else if (p.min != 0 || p.max != float(p.choices.size()) - 1)
                fail(at + "a Choice's range " + num(p.min) + ".." + num(p.max) + " is not 0.." + std::to_string(p.choices.size() - 1) +
                     " (its " + std::to_string(p.choices.size()) + " names)");
            for (auto& c : p.choices)
                if (c.find('\n') != std::string::npos) fail(at + "a line break in a name");
        }
        if ((p.kind == kit::Param::Choice || p.kind == kit::Param::Int) && (p.def != std::round(p.def) || p.min != std::round(p.min) || p.max != std::round(p.max)))
            fail(at + "a stepped parameter with a fractional min, max or default");
        if (p.kind == kit::Param::Bool && (p.min != 0 || p.max != 1)) fail(at + "a Bool's range is not 0..1");
        if (!p.sync_by.empty() && std::none_of(info.params.begin(), info.params.end(), [&](const kit::Param& q) { return q.id == p.sync_by; }))
            fail(at + "sync_by names no parameter: " + p.sync_by);
        if (!p.group.empty()) groups.insert(p.group);
    }
    if (!info.own_mix && !info.mix_group.empty()) groups.insert(info.mix_group);
    if (info.own_mix && !info.mix_group.empty()) fail("mix_group " + info.mix_group + " given, but own_mix: there is no kit Mix");
    auto is_id = [&](const std::string& id) { return ids.count(id) > 0; };
    for (auto& g : info.groups)
        if (!groups.count(g)) fail("Info::groups names " + g + ", which no parameter is in (an empty box)");
    for (auto& g : info.wide_groups)
        if (!groups.count(g)) fail("Info::wide_groups names " + g + ", which no parameter is in");
    for (auto& pg : info.pages)
        if (pg.prefix.empty() || std::none_of(groups.begin(), groups.end(), [&](const std::string& g) { return g.rfind(pg.prefix, 0) == 0; }))
            fail("page " + pg.label + ": no box's name starts with its prefix \"" + pg.prefix + "\"");
    const auto& u = info.units;
    if (!u.units.empty() || !u.group.empty()) {
        if (!groups.count(u.group)) fail("Info::units.group " + u.group + " is no box's name");
        for (auto& id : u.first_line)
            if (!is_id(id)) fail("Info::units.first_line names " + id + ", no parameter");
        for (auto& un : u.units) {
            for (const std::string* id : {&un.runs, &un.bypass, &un.solo})
                if (!id->empty() && !is_id(*id)) fail("unit " + un.label + " names " + *id + ", no parameter");
            if (un.page < -1 || un.page >= int(info.pages.size())) fail("unit " + un.label + "'s page " + std::to_string(un.page) + " is no page");
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    bool update = false, allow_break = false;
    for (int a = 1; a < argc; a++) {
        if (!std::strcmp(argv[a], "--update")) update = true;
        else if (!std::strcmp(argv[a], "--break")) allow_break = true;
        else {
            std::fprintf(stderr, "usage: %s [--update [--break]]\n", argv[0]);
            return 2;
        }
    }
    const kit::Info& info = KIT_MACHINE_NS::machine_type().info;
    const char* path = KIT_SNAPSHOT;
    const std::string accept = std::string(argv[0]) + " --update";
    std::printf("%s: %zu parameters against %s\n", KIT_MACHINE_ID, info.params.size(), path);

    std::vector<std::string> bad;
    invariants(info, bad);
    for (auto& b : bad) std::printf("  FAIL %s\n", b.c_str());

    const Table now = from_info(info);
    const std::string text = write(now);
    std::string old_text;
    bool have = false;
    if (std::ifstream f{path, std::ios::binary}) {
        std::stringstream ss;
        ss << f.rdbuf();
        old_text = ss.str();
        have = true;
    }
    Table was;
    std::string err;
    std::vector<Change> changes;
    if (have && !read(old_text, was, err)) {
        std::printf("  FAIL the snapshot does not read: %s\n", err.c_str());
        have = false;
    }
    if (have) changes = compare(was, now);
    bool breaks = false;
    for (auto& c : changes) {
        std::printf("  %s %s\n", c.breaks ? "BREAKS" : "change", c.what.c_str());
        breaks = breaks || c.breaks;
    }
    const bool same = have && text == old_text;
    if (have && !same && changes.empty()) std::printf("  change the snapshot's text only (its comments or layout)\n");
    if (!have && err.empty()) std::printf("  no snapshot yet\n");

    if (update) {
        if (breaks && !allow_break) {
            std::printf("not written: a change above BREAKS users' saved sessions, presets or automation.\n"
                        "Put it back, or if it is meant (say why in the pull request): %s --break\n", accept.c_str());
            return 1;
        }
        if (!same) {
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            f << text;
            if (!f.good()) {
                std::printf("could not write %s\n", path);
                return 1;
            }
            std::printf("wrote %s\n", path);
        }
        return bad.empty() ? 0 : 1;
    }
    if (!same) {
        std::printf("FAIL: the parameter table is not %s's.\n", path);
        if (breaks)
            std::printf("A change marked BREAKS loses users' saved sessions, presets or automation: put it back. If it is meant,\n"
                        "accept it with %s --break and say why in the pull request.\n", accept.c_str());
        else
            std::printf("Every change keeps saved sessions working. Accept them with %s and commit the snapshot.\n", accept.c_str());
    }
    if (same && bad.empty()) std::printf("  ok   the table is the snapshot's, and keeps the table's rules\n");
    return same && bad.empty() ? 0 : 1;
}
