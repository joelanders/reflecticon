// kit::routing: how a machine's processors are joined, as a line of text the machine gives in its readouts
// (Readouts::routing), which the editor draws over its strip (Info::Units) and from which a machine can work out
// what a Solo asks of each processor. JUCE-free; allocates (control thread only).
//
//   lanes  := lane ('|' lane)*
//   lane   := label ':' expr ':' label        a source, what it runs through, where it goes
//   expr   := term ('>' term)*                 in series, left to right
//   term   := box                              a processor: a run of letters, its units' tags (one box for a program
//                                              that takes two units: "CD")
//           | '(' expr ('+' expr)+ ')'         side by side: the same input to each, their outputs summed
//           | '{' expr '}'                     a feedback loop: the end's output back into the start's input too
//   label  := any text without ':' '|'         lanes with the same input label share that input (a fork), lanes
//                                              with the same output label are summed into it
//
// The DP/Pro's Stereo: Serial is "In:A>B:Out", its 2-Mono: Dual Mono "L:A:L|R:B:R"; a DP/4 configuration of one
// source with its pairs in series, the second pair side by side, "In:A>B>(C+D):Out".
#pragma once
#include <cctype>
#include <map>
#include <string>
#include <vector>

namespace kit::routing {

struct Node {
    enum Kind { Box, Series, Parallel, Loop } kind = Box;
    std::string units;         // Box: its units' tags, one letter each
    std::vector<Node> kids;    // Series and Parallel: in order; Loop: the one inside
};
struct Lane {
    std::string in, out;
    Node body;
};

namespace detail {
struct Parser {
    const std::string& s;
    size_t at = 0;
    bool ok = true;
    char peek() const { return at < s.size() ? s[at] : '\0'; }
    bool eat(char c) {
        if (peek() != c) return false;
        at++;
        return true;
    }
    Node term() {
        Node n;
        if (eat('(')) {
            n.kind = Node::Parallel;
            n.kids.push_back(expr());
            while (eat('+')) n.kids.push_back(expr());
            ok = ok && eat(')') && n.kids.size() >= 2;
        } else if (eat('{')) {
            n.kind = Node::Loop;
            n.kids.push_back(expr());
            ok = ok && eat('}');
        } else {
            while (std::isalpha(static_cast<unsigned char>(peek()))) n.units += s[at++];
            ok = ok && !n.units.empty();
        }
        return n;
    }
    Node expr() {
        Node first = term();
        if (peek() != '>') return first;
        Node n;
        n.kind = Node::Series;
        n.kids.push_back(std::move(first));
        while (ok && eat('>')) n.kids.push_back(term());
        return n;
    }
    std::string label() {
        std::string t;
        while (at < s.size() && s[at] != ':' && s[at] != '|') t += s[at++];
        return t;
    }
};
}  // namespace detail

// The lanes of a routing line; empty if it does not parse.
inline std::vector<Lane> parse(const std::string& line) {
    std::vector<Lane> lanes;
    if (line.empty()) return lanes;
    detail::Parser p{line};
    do {
        Lane l;
        l.in = p.label();
        p.ok = p.ok && p.eat(':');
        l.body = p.expr();
        p.ok = p.ok && p.eat(':');
        l.out = p.label();
        lanes.push_back(std::move(l));
    } while (p.ok && p.eat('|'));
    if (!p.ok || p.at != line.size()) lanes.clear();
    return lanes;
}

// The units' tags in a node (or lanes), in order.
inline void tags(const Node& n, std::string& out) {
    out += n.units;
    for (auto& k : n.kids) tags(k, out);
}

// What a Solo asks of each unit: for every tag in the lanes, 0 as it is, 1 passing its input on unchanged (its dry
// path, as a bypass), 2 silent. `soloed` holds the soloed tags; none soloed, every unit as it is. The units the
// soloed ones are heard through (in series with them) pass their input on; the rest are silenced: the other
// branches beside a soloed unit, the lanes with none, and where a soloed unit feeds several branches side by side,
// all but the first (so it is heard once).
inline std::map<char, int> solo_plan(const std::vector<Lane>& lanes, const std::string& soloed) {
    std::map<char, int> plan;
    auto has = [&](const Node& n) {
        std::string t;
        tags(n, t);
        return t.find_first_of(soloed) != std::string::npos;
    };
    auto set = [&](const Node& n, int how) {
        std::string t;
        tags(n, t);
        for (char c : t) plan[c] = how;
    };
    struct Walk {
        std::map<char, int>& plan;
        const std::string& soloed;
        decltype(has)& holds;
        decltype(set)& put;
        void pass(const Node& n) {   // the signal must get through n
            switch (n.kind) {
            case Node::Box:
                put(n, holds(n) ? 0 : 1);
                break;
            case Node::Series:
            case Node::Loop:
                for (auto& k : n.kids) pass(k);
                break;
            case Node::Parallel: {
                bool any = false;
                for (auto& k : n.kids) any = any || holds(k);
                bool first = true;
                for (auto& k : n.kids) {
                    if (any ? holds(k) : first) pass(k);
                    else put(k, 2);
                    first = false;
                }
                break;
            }
            }
        }
    };
    if (soloed.empty()) {
        for (auto& l : lanes) set(l.body, 0);
        return plan;
    }
    Walk w{plan, soloed, has, set};
    for (auto& l : lanes) {
        if (has(l.body)) w.pass(l.body);
        else set(l.body, 2);
    }
    return plan;
}

}  // namespace kit::routing
