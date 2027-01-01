// Position, PointSize, ClipDistance and CullDistance of a geometry or tessellation shader, moved from variables of their own into a block, as glslang always writes them.
// The compiler of HUAWEI's Maleoon dies of the former (a null pointer at 0x40 in cmpbe_v2_compile_multiple_shaders). MaliBridge (github.com/ASEbrahim/MaliBridge) has found the same out about Arm's, from which it seems to come. Mesa's zink writes every shader so.
#pragma once
#include <cstdint>
#include <cstddef>
#include <unordered_map>
#include <vector>

namespace corners {
enum : uint32_t { Name = 5, EntryPoint = 15, TypeInt = 21, TypeArray = 28, TypeStruct = 30, TypePointer = 32, Constant = 43, Function = 54, Variable = 59, Load = 61, Store = 62, AccessChain = 65, InBoundsAccessChain = 66, Decorate = 71, MemberDecorate = 72 };
enum : uint32_t { Block = 2, BuiltIn = 11, Invariant = 18, Input = 1, Output = 3 };

struct Loose { uint32_t builtIn = ~0u, pointer = 0, type = 0, length = 0, side = 0, member = 0, constant = 0; bool invariant = false; };

// The code with blocks, or nothing if there is nothing to do or something is used in a way that is not expected here
inline std::vector<uint32_t> gathered(const uint32_t* code, size_t words) {
    struct Type { uint32_t op, a, b; };
    std::unordered_map<uint32_t, Type> types;
    std::unordered_map<uint32_t, Loose> loose;
    uint32_t model = ~0u, whole = 0;
    size_t functions = 0;
    if (words < 6) return {};
    for (size_t i = 5; i < words; i += code[i] >> 16) {
        const uint32_t n = code[i] >> 16, op = code[i] & 0xffff;
        if (!n || i + n > words) return {};
        const uint32_t* w = code + i;
        if (op == EntryPoint) { if (model != ~0u) return {}; model = w[1]; }
        else if (op == Decorate && n >= 4 && w[2] == BuiltIn && (w[3] <= 1 || w[3] == 3 || w[3] == 4)) loose[w[1]].builtIn = w[3];
        else if (op == TypeInt && w[2] == 32 && !whole) whole = w[1];
        else if (op == TypeArray) types[w[1]] = {op, w[2], w[3]};
        else if (op == TypePointer) types[w[1]] = {op, w[3], w[2]};
        else if (op == Variable) { if (auto it = loose.find(w[2]); it != loose.end()) { it->second.pointer = w[1]; it->second.side = w[3]; } }
        else if (op == Function) { functions = i; break; }
    }
    // control and evaluation of tessellation, geometry
    if (!functions || model < 1 || model > 3 || loose.empty()) return {};
    for (size_t i = 5; i < functions; i += code[i] >> 16) if ((code[i] & 0xffff) == Decorate && code[i + 2] == Invariant) if (auto it = loose.find(code[i + 1]); it != loose.end()) it->second.invariant = true;

    uint32_t bound = code[3];
    std::vector<uint32_t> notes, things; // decorations, and what is declared
    auto put = [](std::vector<uint32_t>& to, uint32_t op, std::initializer_list<uint32_t> rest) { to.push_back(uint32_t(rest.size() + 1) << 16 | op); to.insert(to.end(), rest); };
    if (!whole) { whole = bound++; put(things, TypeInt, {whole, 32, 0}); }
    uint32_t blocks[4]{};
    for (uint32_t side : {uint32_t(Input), uint32_t(Output)}) {
        const bool each = side == Input || model == 1; // one for every corner
        uint32_t length = 0, members = 0;
        std::vector<uint32_t> kinds;
        const uint32_t type = bound;
        for (uint32_t builtIn : {0u, 1u, 3u, 4u}) for (auto& [id, l] : loose) {
            if (l.side != side || l.builtIn != builtIn) continue;
            auto p = types.find(l.pointer);
            if (p == types.end()) return {};
            l.type = p->second.a;
            if (each) {
                auto a = types.find(l.type);
                if (a == types.end() || a->second.op != TypeArray || (length && length != a->second.b)) return {};
                l.type = a->second.a; length = a->second.b;
            }
            if (!members) bound++;
            l.member = members++; l.constant = bound++;
            kinds.push_back(l.type);
            put(things, Constant, {whole, l.constant, l.member});
            put(notes, MemberDecorate, {type, l.member, BuiltIn, builtIn});
            if (l.invariant) put(notes, MemberDecorate, {type, l.member, Invariant});
        }
        if (!members) continue;
        put(notes, Decorate, {type, Block});
        things.push_back((2 + members) << 16 | TypeStruct); things.push_back(type); things.insert(things.end(), kinds.begin(), kinds.end());
        uint32_t held = type;
        if (each) { held = bound++; put(things, TypeArray, {held, type, length}); }
        const uint32_t pointer = bound++;
        blocks[side] = bound++;
        put(things, TypePointer, {pointer, side, held});
        put(things, Variable, {pointer, blocks[side], side});
    }
    if (!blocks[Input] && !blocks[Output]) return {};

    std::vector<uint32_t> to(code, code + 5);
    to.reserve(words + 256);
    bool noted = false;
    auto isLoose = [&](uint32_t id) -> const Loose* { auto it = loose.find(id); return it != loose.end() && it->second.side && blocks[it->second.side] ? &it->second : nullptr; };
    for (size_t i = 5; i < words; i += code[i] >> 16) {
        const uint32_t n = code[i] >> 16, op = code[i] & 0xffff;
        const uint32_t* w = code + i;
        if (!n || i + n > words) return {};
        if (i == functions) to.insert(to.end(), things.begin(), things.end());
        if (!noted && (op == Decorate || op == MemberDecorate)) { to.insert(to.end(), notes.begin(), notes.end()); noted = true; }
        if (op == EntryPoint) {
            size_t k = 3;
            while (k < n) { const uint32_t c = w[k++]; if (!(c >> 24) || !(c >> 16 & 255) || !(c >> 8 & 255) || !(c & 255)) break; } // the name ends with a zero
            const size_t at = to.size();
            to.insert(to.end(), w, w + k);
            for (; k < n; k++) if (!isLoose(w[k])) to.push_back(w[k]);
            for (uint32_t b : blocks) if (b) to.push_back(b);
            to[at] = uint32_t(to.size() - at) << 16 | EntryPoint;
            continue;
        }
        if ((op == Name || op == Decorate) && isLoose(w[1])) continue;
        if (op == Variable && isLoose(w[2])) continue;
        if (op == AccessChain || op == InBoundsAccessChain) if (auto* l = isLoose(w[3])) {
            const bool each = l->side == Input || model == 1;
            if (each && n < 5) return {};
            to.push_back((n + 1) << 16 | op); to.push_back(w[1]); to.push_back(w[2]); to.push_back(blocks[l->side]);
            uint32_t k = 4;
            if (each) to.push_back(w[k++]);
            to.push_back(l->constant);
            to.insert(to.end(), w + k, w + n);
            continue;
        }
        if (op == Load || op == Store) if (auto* l = isLoose(w[op == Load ? 3 : 1])) {
            if (l->side == Input || model == 1) return {}; // all corners at once
            const uint32_t at = bound++;
            put(to, AccessChain, {l->pointer, at, blocks[l->side], l->constant});
            to.insert(to.end(), w, w + n);
            to[to.size() - n + (op == Load ? 3 : 1)] = at;
            continue;
        }
        if (i > functions) for (uint32_t k = 1; k < n && (op == 57 /* a call */ || op == 63 || op == 64 /* copies */ || op == 67 || op == 70 || op == 83 || op == 169 || op == 245); k++) if (isLoose(w[k])) return {};
        to.insert(to.end(), w, w + n);
    }
    to[3] = bound;
    return to;
}
}
