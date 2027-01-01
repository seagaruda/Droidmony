// HUAWEI's shader compiler follows null pointers of its own: one shader that it does not like, the program that draws ends, and with it HarmonyOS' app.
// Here such a fault ends only the call. The pipeline is made with shaders that draw nothing, and the log gets those that it died of.
// What the driver holds at that moment (locks, memory) stays held. So its pipeline caches are not touched afterwards, what it died of is not given to it again,
// and if it does not come back from a later call or falls too often, the process ends, as it would have the first time.
#pragma once
#include <setjmp.h>
#include <signal.h>
#include <sys/syscall.h>
#include <time.h>
#include <zlib.h>
#include <set>

namespace net {
static std::atomic<unsigned> falls;
static constexpr unsigned enough = 12;
static thread_local sigjmp_buf* under;
static constexpr int kinds[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT};
static struct sigaction older[32];
static void fell(int sig, siginfo_t* i, void*) {
    if (auto* to = under) { under = nullptr; siglongjmp(*to, sig); }
    // not a compiler's: whoever was here before has his turn
    sigaction(sig, &older[sig], nullptr);
    if (i->si_code <= 0) syscall(SYS_rt_tgsigqueueinfo, getpid(), gettid(), sig, i); // it was sent and does not come by itself again
}
static long seconds() { timespec t{}; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + 1; }
static std::atomic<long> since[32]; // what is under way after a fall
struct Clock {
    std::atomic<long>* slot = nullptr;
    Clock() { if (falls) for (auto& s : since) if (long none = 0; s.compare_exchange_strong(none, seconds())) { slot = &s; break; } }
    ~Clock() { if (slot) *slot = 0; }
};
static void* watch(void*) {
    for (;;) {
        sleep(5);
        for (auto& s : since) if (const long t = s; t && seconds() - t > 30) { WARN("the phone's shader compiler does not come back after a fault"); abort(); }
    }
}
static void stretch() {
    static std::once_flag once;
    std::call_once(once, [] {
        struct sigaction a{};
        a.sa_sigaction = fell; a.sa_flags = SA_SIGINFO | SA_ONSTACK;
        for (int s : kinds) sigaction(s, &a, &older[s]);
    });
}
static void counted() {
    static std::once_flag once;
    falls++;
    std::call_once(once, [] { pthread_t t; if (!pthread_create(&t, nullptr, watch, nullptr)) pthread_detach(t); });
}
// 0, or the signal that the call ended with
template<class Call> static int over(Call&& call) { // nothing static in here: every caller has its own
    stretch();
    if (falls >= enough) { call(); return 0; }
    Clock clock;
    sigjmp_buf here;
    if (const int sig = sigsetjmp(here, 1)) { counted(); return sig; }
    under = &here;
    call();
    under = nullptr;
    return 0;
}

// gl_Position = vec4(2, 2, 2, 1); gl_PointSize = 1
static constexpr uint32_t outside[] = {
    0x7230203, 0x10000, 0x8000b, 21, 0, 0x20011, 1, 0x6000b, 1, 0x4c534c47, 0x6474732e, 0x3035342e, 0, 0x3000e, 0, 1, 0x6000f, 0, 4, 0x6e69616d, 0, 10, 0x30047, 8, 2,
    0x50048, 8, 0, 11, 0, 0x50048, 8, 1, 11, 1, 0x20013, 2, 0x30021, 3, 2, 0x30016, 6, 32, 0x40017, 7, 6, 4, 0x4001e, 8, 7, 6, 0x40020, 9, 3, 8, 0x4003b, 9, 10, 3, 0x40015,
    11, 32, 1, 0x4002b, 11, 12, 0, 0x4002b, 6, 13, 0x40000000, 0x4002b, 6, 14, 0x3f800000, 0x7002c, 7, 15, 13, 13, 13, 14, 0x40020, 16, 3, 7, 0x4002b, 11, 18, 1, 0x40020, 19,
    3, 6, 0x50036, 2, 4, 0, 3, 0x200f8, 5, 0x50041, 16, 17, 10, 12, 0x3003e, 17, 15, 0x50041, 19, 20, 10, 18, 0x3003e, 20, 14, 0x100fd, 0x10038};
// void main() {} for a fragment, and for a group of one
static constexpr uint32_t nothing[] = {
    0x7230203, 0x10000, 0x8000b, 6, 0, 0x20011, 1, 0x6000b, 1, 0x4c534c47, 0x6474732e, 0x3035342e, 0, 0x3000e, 0, 1, 0x5000f, 4, 4, 0x6e69616d, 0, 0x30010, 4, 7, 0x20013, 2,
    0x30021, 3, 2, 0x50036, 2, 4, 0, 3, 0x200f8, 5, 0x100fd, 0x10038};
static constexpr uint32_t idle[] = {
    0x7230203, 0x10000, 0x8000b, 6, 0, 0x20011, 1, 0x6000b, 1, 0x4c534c47, 0x6474732e, 0x3035342e, 0, 0x3000e, 0, 1, 0x5000f, 5, 4, 0x6e69616d, 0, 0x60010, 4, 17, 1, 1, 1,
    0x20013, 2, 0x30021, 3, 2, 0x50036, 2, 4, 0, 3, 0x200f8, 5, 0x100fd, 0x10038};
template<size_t n> static VkShaderModule module(VkDevice d, const uint32_t (&code)[n]) {
    VkShaderModuleCreateInfo c{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, sizeof code, code};
    VkShaderModule m{};
    return vkCreateShaderModule(d, &c, nullptr, &m) ? VK_NULL_HANDLE : m;
}

// A shader for the log: packed (zlib), in lines of base64. Only for the file, Android's own log is not for that
static void write64(unsigned number, uint32_t stage, const std::vector<uint32_t>& code) {
    if (logFile < 0 || code.empty() || code.size() > 64u << 10) return;
    uLongf n = compressBound(code.size() * 4);
    std::vector<unsigned char> packed(n);
    if (compress2(packed.data(), &n, (const unsigned char*)code.data(), code.size() * 4, 9)) return;
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    constexpr size_t step = 480; // of bytes, 640 letters
    const size_t lines = (n + step - 1) / step;
    for (size_t l = 0; l < lines; l++) {
        char line[740];
        int k = snprintf(line, 64, "spv %d.%u %x %zu/%zu ", getpid(), number, stage, l + 1, lines);
        for (size_t i = l * step; i < n && i < (l + 1) * step; i += 3) {
            const uint32_t v = packed[i] << 16 | (i + 1 < n ? packed[i + 1] << 8 : 0) | (i + 2 < n ? packed[i + 2] : 0);
            line[k++] = digits[v >> 18]; line[k++] = digits[v >> 12 & 63];
            line[k++] = i + 1 < n ? digits[v >> 6 & 63] : '='; line[k++] = i + 2 < n ? digits[v & 63] : '=';
        }
        line[k++] = '\n';
        (void)!write(logFile, line, k);
    }
}
}
