// What travels beside a buffer (drivers/display/metadata.h). On the computer: c++ -std=c++20 -pthread -Iprotocol -o /tmp/metadata tests/metadata.cc && /tmp/metadata
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <thread>
#include <vector>
#include "../drivers/display/metadata.h"
using namespace msh_buffer;
struct Handle { int fd; unsigned reserveFds, reserveInts; int reserve[2]; };
static int bad; static void is(bool ok, const char* what) { if (!ok) { bad++; printf("WRONG: %s\n", what); } }
static Handle make() { return {-1, 1, 1, {allocate_metadata(), tag}}; }
static void drop(Handle& h) { forget(h); close(h.reserve[0]); h.reserve[0] = -1; }
static bool set(const Handle& h, uint32_t key, uint32_t v) { Mapping m(h); if (!m.m) return false; for (auto& e : m.m->e) if (!e.key || e.key == key + 1) { e.key = key + 1; e.len = 4; memcpy(e.data, &v, 4); return true; } return false; }
static uint32_t get(const Handle& h, uint32_t key) { Mapping m(h); if (!m.m) return ~0u; for (auto& e : m.m->e) if (e.key == key + 1) { uint32_t v; memcpy(&v, e.data, 4); return v; } return ~0u; }
static int mapped() { int n = 0; for (auto& k : kept) n += k.at != nullptr; return n; }
static int pinned() { int n = 0; for (auto& k : kept) n += (int)k.pins; return n; }
static int maps() { FILE* f = fopen("/proc/self/maps", "r"); char l[512]; int n = 0; while (fgets(l, sizeof l, f)) n += strstr(l, "msh-metadata") != nullptr; fclose(f); return n; }
int main() {
  { Handle a = make(), b = make(); is(set(a, 5, 7) && set(b, 5, 8) && get(a, 5) == 7 && get(b, 5) == 8, "two buffers"); is(get(a, 6) == ~0u, "a key that is not there"); is(mapped() == 2 && maps() == 2, "both stay mapped");
    Handle c = a; c.reserve[0] = dup(a.reserve[0]); is(get(c, 5) == 7 && mapped() == 2, "another number for the same file"); close(c.reserve[0]); drop(a); is(mapped() == 1 && maps() == 1, "given back"); drop(b); is(!mapped() && !maps(), "both given back"); }
  { std::vector<Handle> v; for (int i = 0; i < 100; i++) { v.push_back(make()); is(set(v[i], 1, (uint32_t)i), "one of many"); } is(mapped() == 16 && maps() == 16, "no more than 16"); for (int i = 0; i < 100; i++) is(get(v[i], 1) == (uint32_t)i, "one of many, read"); for (auto& h : v) drop(h); is(!maps(), "many given back"); }
  { Handle a = make(); set(a, 1, 11); const int n = a.reserve[0]; drop(a); Handle b = make(); is(b.reserve[0] == n, "the number is used again"); is(get(b, 1) == ~0u, "the old table for a new buffer"); drop(b); }
  { Handle no = {-1, 0, 0, {-1, 0}}; Mapping m(no); is(!m.m, "a buffer without a table"); int p[2]; if (pipe(p)) return 1; Handle odd = {-1, 1, 1, {p[0], tag}}; Mapping o(odd); is(!o.m, "a file of another kind"); close(p[0]); close(p[1]);
    int f = (int)syscall(SYS_memfd_create, "x", 3u); if (ftruncate(f, sizeof(Metadata))) return 1; Handle open = {-1, 1, 1, {f, tag}}; Mapping u(open); is(!u.m && !mapped(), "a file that is not sealed"); close(f); }
  { std::vector<Handle> v; for (int i = 0; i < 24; i++) v.push_back(make()); std::vector<std::thread> t; for (int k = 0; k < 24; k++) t.emplace_back([&, k] { Mapping m(v[k]); is(m.m != nullptr, "all at once"); usleep(20000); }); for (auto& x : t) x.join(); is(!pinned() && mapped() <= 16 && maps() == mapped(), "more in use than can be kept"); for (auto& h : v) drop(h); is(!maps(), "these given back"); }
  { Handle a[3] = {make(), make(), make()}; for (auto& h : a) { Mapping m(h); m.m->e[0].key = 1; m.m->e[0].len = 8; } auto add = [&](int n) { for (int i = 0; i < n; i++) { Mapping m(a[i % 3]); if (!m.m) { is(false, "no turn"); continue; } uint64_t x; memcpy(&x, m.m->e[0].data, 8); x++; memcpy(m.m->e[0].data, &x, 8); } };
    const int kids = 3; for (int k = 0; k < kids; k++) if (!fork()) { std::thread x([&] { add(3000); }); add(3000); x.join(); _exit(bad ? 1 : 0); } std::thread x([&] { add(3000); }); add(3000); x.join(); int st; for (int k = 0; k < kids; k++) { wait(&st); is(!st, "a child"); }
    for (auto& h : a) { Mapping m(h); uint64_t n; memcpy(&n, m.m->e[0].data, 8); is(n == 8000, "four programs with two threads each count"); } for (auto& h : a) drop(h); }
  { Handle a = make(); set(a, 1, 3); pid_t p = fork(); if (!p) { Mapping m(a); _exit(0 * (m.m ? 1 : 0)); } int st; waitpid(p, &st, 0); is(get(a, 1) == 3, "the owner died"); drop(a); }
  printf(bad ? "%d wrong\n" : "right\n", bad); return bad != 0; }
