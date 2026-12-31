// For a driver that takes buffers of Android's, but no dma-buf and no memory of a program: that of HUAWEI's Maleoon (Kirin 9000S and later).
// HarmonyOS' side goes on naming a buffer by its dma-buf. The app made that buffer (native/screen.cc) and lends it to this program, and the driver gets it in the dma-buf's place.
// Memory that a program of HarmonyOS' and the GPU use together is such a buffer, too: plain bytes, whose file the program maps. A short trial at the start tells whether that works on this phone, and whether each side sees at once what the other one writes.
#pragma once
#include <android/hardware_buffer.h>
#include <atomic>
#include <dlfcn.h>
#include <errno.h>
#include <mutex>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

namespace lent {
constexpr auto dmaBuf = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
constexpr auto androids = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
// What HarmonyOS' side is told that there is, and what the driver is asked for instead
constexpr const char* promised[] = {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME, VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME}; // of the last only that rows lie one after the other
constexpr const char* needed[] = {VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME};
static bool isPromised(const char* name) {
    for (auto* p : promised) if (!strcmp(p, name)) return true;
    return false;
}

template<class T> static T* find(const void* chain, VkStructureType type) {
    for (auto* s = (VkBaseOutStructure*)chain; s; s = s->pNext) if (s->sType == type) return (T*)s;
    return nullptr;
}
// Takes a structure out of the chain behind `owner`
template<class T> static T* take(void* owner, VkStructureType type) {
    for (auto* s = (VkBaseOutStructure*)owner; s->pNext; s = s->pNext) if (s->pNext->sType == type) {
        auto* found = s->pNext;
        s->pNext = found->pNext;
        return (T*)found;
    }
    return nullptr;
}

// ---- buffers ----
struct NativeHandle { int version, files, ints, data[]; }; // Android's native_handle_t
static const NativeHandle* (*handleOf)(const AHardwareBuffer*); // not in the NDK
static void start() {
    if (void* l = dlopen("libnativewindow.so", RTLD_NOW)) *(void**)&handleOf = dlsym(l, "AHardwareBuffer_getNativeHandle");
    if (!handleOf) WARN("no AHardwareBuffer_getNativeHandle");
}
// Of a buffer's files the one that is its memory: Kirin's have a second one with a page of notes, others put theirs before it
static int memoryOf(const AHardwareBuffer* b, uint64_t least) {
    auto* h = handleOf && b ? handleOf(b) : nullptr;
    int other = -1;
    for (int i = 0; h && i < h->files; i++) {
        off_t n = lseek(h->data[i], 0, SEEK_END);
        if (n <= 0 || uint64_t(n) < least) continue;
        char path[40], name[32]{};
        snprintf(path, sizeof path, "/proc/self/fd/%d", h->data[i]);
        if (readlink(path, name, sizeof name - 1) > 0 && strstr(name, "dmabuf")) return h->data[i];
        if (other < 0) other = h->data[i];
    }
    return other;
}
static AHardwareBuffer* bytes(uint64_t n, uint64_t use) {
    AHardwareBuffer_Desc d{};
    d.width = uint32_t(n); d.height = d.layers = 1;
    d.format = AHARDWAREBUFFER_FORMAT_BLOB; d.usage = use;
    AHardwareBuffer* b = nullptr;
    return n && n <= UINT32_MAX && !AHardwareBuffer_allocate(&d, &b) ? b : nullptr;
}
// Memory that the processor keeps in its caches and the GPU does not look into: what was written there goes to memory (end), and what is to be read is forgotten there first (begin), written lines not without going to memory.
// Line by line and only where it is wanted. The kernel's way (DMA_BUF_IOCTL_SYNC) is for all of a buffer, and in two steps: what another thread writes between them, anywhere in the buffer, would be lost
static bool help(int fd, void* map, uint64_t from, uint64_t n, bool begin) {
#ifdef __aarch64__
    (void)fd;
    if (map == MAP_FAILED) return false;
    uint64_t about;
    asm("mrs %0, ctr_el0" : "=r"(about));
    const uintptr_t line = 4u << (about >> 16 & 15), end = uintptr_t(map) + from + n;
    asm volatile("dsb sy" ::: "memory");
    for (uintptr_t p = (uintptr_t(map) + from) & ~(line - 1); p < end; p += line) {
        if (begin) asm volatile("dc civac, %0" :: "r"(p) : "memory");
        else asm volatile("dc cvac, %0" :: "r"(p) : "memory");
    }
    asm volatile("dsb sy" ::: "memory");
    return true;
#else // another processor: only in tests
    (void)map; (void)from; (void)n;
    auto say = [&](uint64_t flags) {
        int r;
        do r = ioctl(fd, _IOW('b', 0, uint64_t), &flags); while (r < 0 && (errno == EINTR || errno == EAGAIN));
        return !r;
    };
    return say(3 | 4) && (!begin || say(3));
#endif
}

// The app's door: it is told the number of a dma-buf and sends the buffer
struct Door {
    int socket = -1;
    std::mutex lock;
    struct Held { uint64_t number; AHardwareBuffer* buffer; } held[8]{}; // asked about, but not yet imported
    unsigned at = 0;
    void put(uint64_t number, AHardwareBuffer* b) {
        auto& h = held[at++ % 8];
        if (h.buffer) AHardwareBuffer_release(h.buffer);
        AHardwareBuffer_acquire(b);
        h = {number, b};
    }
    // The caller lets go of it (AHardwareBuffer_release). last: it is not asked for again
    AHardwareBuffer* get(int fd, bool last) {
        struct stat st{};
        if (socket < 0 || fd < 0 || fstat(fd, &st)) return nullptr;
        const uint64_t number = st.st_ino;
        std::lock_guard guard(lock);
        for (auto& h : held) if (h.buffer && h.number == number) {
            auto* b = h.buffer;
            if (last) h = {}; else AHardwareBuffer_acquire(b);
            return b;
        }
        int answer = -1;
        ssize_t n;
        if (send(socket, &number, sizeof number, MSG_NOSIGNAL) != sizeof number) n = -1;
        else do n = recv(socket, &answer, sizeof answer, 0); while (n < 0 && errno == EINTR);
        AHardwareBuffer* b = nullptr;
        if (n == sizeof answer && !answer) answer = AHardwareBuffer_recvHandleFromUnixSocket(socket, &b);
        if (n != sizeof answer || answer || !b) {
            static std::atomic<unsigned> said;
            if (said++ < 20) WARN("the app does not lend buffer %llu (%lld bytes): %d", (unsigned long long)number, (long long)st.st_size, n == sizeof answer ? answer : -errno);
            return nullptr;
        }
        if (!last) put(number, b);
        return b;
    }
};
static Door door;

// ---- memory used together ----
struct Kind { uint64_t use = 0; bool cached = false, coherent = false; }; // coherent: each side sees what the other one writes, without help()
struct Shared {
    uint32_t type = UINT32_MAX; // the driver's memory type for them
    Kind direct, cached;        // the first is always coherent for who uses it; the second may ask him to say when he has written
    bool good() const { return type != UINT32_MAX; }
};

class Trial {
    VkPhysicalDevice gpu;
    VkDevice device{};
    VkQueue queue{};
    VkCommandPool pool{};
    VkCommandBuffer commands{};
    VkFence done{};
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID describe{};
    VkPhysicalDeviceMemoryProperties types{};
    static uint32_t pattern(uint32_t round, uint32_t i) { return (i + round * 7919 + 1) * 0x9e3779b9u ^ round; }

    uint32_t choose(uint32_t bits) const {
        constexpr VkMemoryPropertyFlags wish[] = {
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 0};
        for (auto w : wish) for (uint32_t i = 0; i < types.memoryTypeCount; i++) {
            auto f = types.memoryTypes[i].propertyFlags;
            if ((bits >> i & 1) && (f & w) == w && !(f & (VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT))) return i;
        }
        return UINT32_MAX;
    }
public:
    char why[96] = "not tried";
    explicit Trial(VkPhysicalDevice g) : gpu(g) {}
    ~Trial() {
        if (!device) return;
        vkDeviceWaitIdle(device);
        if (done) vkDestroyFence(device, done, nullptr);
        if (pool) vkDestroyCommandPool(device, pool, nullptr);
        vkDestroyDevice(device, nullptr);
    }
    bool open() {
        vkGetPhysicalDeviceMemoryProperties(gpu, &types);
        uint32_t family = 0, n = 1;
        VkQueueFamilyProperties f{};
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, &f);
        float one = 1;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, 1, &one};
        VkDeviceCreateInfo c{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        c.queueCreateInfoCount = 1; c.pQueueCreateInfos = &q;
        c.enabledExtensionCount = sizeof needed / sizeof *needed; c.ppEnabledExtensionNames = needed;
        VkResult r = n ? vkCreateDevice(gpu, &c, nullptr, &device) : VK_ERROR_INITIALIZATION_FAILED;
        if (r) { device = nullptr; snprintf(why, sizeof why, "no device (%d)", r); return false; }
        vkGetDeviceQueue(device, family, 0, &queue);
        describe = (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(device, "vkGetAndroidHardwareBufferPropertiesANDROID");
        VkCommandPoolCreateInfo p{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, family};
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (!describe || vkCreateCommandPool(device, &p, nullptr, &pool) || vkCreateFence(device, &fc, nullptr, &done)) { snprintf(why, sizeof why, "no means"); return false; }
        VkCommandBufferAllocateInfo a{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        if (vkAllocateCommandBuffers(device, &a, &commands)) { snprintf(why, sizeof why, "no commands"); return false; }
        return true;
    }
    // This program writes, the GPU copies, this program reads what it had read before, three times. 1: all right, 0: one of them saw old values, -1: it cannot be done. helped: with help() around it
    int run(uint64_t use, bool helped, uint32_t& type) {
        constexpr uint32_t half = 1u << 17, words = half / 4;
        auto* b = bytes(2 * half, use);
        const int fd = memoryOf(b, 2 * half);
        void* map = fd < 0 ? MAP_FAILED : mmap(nullptr, 2 * half, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        VkBuffer buffer{};
        VkDeviceMemory memory{};
        int verdict = -1;
        do {
            if (!b) { snprintf(why, sizeof why, "no such buffer"); break; }
            if (map == MAP_FAILED) { snprintf(why, sizeof why, "its file %d cannot be mapped (%d)", fd, errno); break; }
            VkAndroidHardwareBufferPropertiesANDROID about{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
            VkResult r = describe(device, b, &about);
            if (r) { snprintf(why, sizeof why, "the driver does not know it (%d)", r); break; }
            VkBufferCreateInfo c{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            c.size = 2 * half;
            c.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
            if ((r = vkCreateBuffer(device, &c, nullptr, &buffer))) { buffer = {}; snprintf(why, sizeof why, "no Vulkan buffer (%d)", r); break; }
            VkMemoryRequirements need{};
            vkGetBufferMemoryRequirements(device, buffer, &need);
            const uint32_t bits = about.memoryTypeBits & need.memoryTypeBits, t = type != UINT32_MAX && (bits >> type & 1) ? type : choose(bits);
            if (t == UINT32_MAX || need.size > about.allocationSize) { snprintf(why, sizeof why, "types %x and %x, %llu bytes of %llu", about.memoryTypeBits, need.memoryTypeBits, (unsigned long long)need.size, (unsigned long long)about.allocationSize); break; }
            VkImportAndroidHardwareBufferInfoANDROID in{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, nullptr, b};
            VkMemoryAllocateInfo m{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &in, about.allocationSize, t};
            if ((r = vkAllocateMemory(device, &m, nullptr, &memory))) { memory = {}; snprintf(why, sizeof why, "the driver does not take it (%d)", r); break; }
            if ((r = vkBindBufferMemory(device, buffer, memory, 0))) { snprintf(why, sizeof why, "not bound (%d)", r); break; }
            type = t;
            auto* cpu = (volatile uint32_t*)map;
            verdict = 1;
            for (uint32_t round = 0; round < 3 && verdict == 1; round++) {
                uint32_t sum = 0, first = words, seen = 0;
                if (helped) help(fd, map, 0, 2 * half, true);
                for (uint32_t i = 0; i < words; i++) { cpu[i] = pattern(round, i); cpu[words + i] = ~pattern(round, i); }
                for (uint32_t i = 0; i < words; i++) sum += cpu[words + i];
                if (helped) help(fd, map, 0, 2 * half, false);
                if ((r = copy(buffer, half))) { snprintf(why, sizeof why, "the copy failed (%d, %x)", r, sum); verdict = -1; break; }
                if (helped) help(fd, map, 0, 2 * half, true);
                for (uint32_t i = 0; i < words; i++) if (cpu[words + i] != pattern(round, i)) { if (first == words) first = i, seen = cpu[words + i]; verdict = 0; }
                if (helped) help(fd, map, 0, 2 * half, false);
                if (!verdict) snprintf(why, sizeof why, "round %u: word %u is %08x, not %08x", round, first, seen, pattern(round, first));
            }
            if (verdict == 1) snprintf(why, sizeof why, "type %u of %x", t, bits);
        } while (false);
        if (buffer) vkDestroyBuffer(device, buffer, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        if (map != MAP_FAILED) munmap(map, 2 * half);
        if (b) AHardwareBuffer_release(b);
        return verdict;
    }
private:
    VkResult copy(VkBuffer buffer, uint32_t half) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        VkResult r = vkBeginCommandBuffer(commands, &begin);
        if (r) return r;
        VkMemoryBarrier in{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_HOST_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT}, out{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        VkBufferCopy all{0, half, half};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &in, 0, nullptr, 0, nullptr);
        vkCmdCopyBuffer(commands, buffer, buffer, 1, &all);
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &out, 0, nullptr, 0, nullptr);
        if ((r = vkEndCommandBuffer(commands))) return r;
        VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        s.commandBufferCount = 1; s.pCommandBuffers = &commands;
        if ((r = vkResetFences(device, 1, &done)) || (r = vkQueueSubmit(queue, 1, &s, done))) return r;
        return vkWaitForFences(device, 1, &done, VK_TRUE, 3000000000ull);
    }
};

static Shared probe(VkPhysicalDevice gpu) {
    constexpr uint64_t often = AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER,
                       rarely = AHARDWAREBUFFER_USAGE_CPU_READ_RARELY | AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY | AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER;
    Shared s;
    Trial t(gpu);
    if (!t.open()) { WARN("memory used together: %s", t.why); return s; }
    char said[3][sizeof t.why] = {"-", "-", "-"};
    auto run = [&](int i, uint64_t use, bool helped, uint32_t& type) { int v = t.run(use, helped, type); memcpy(said[i], t.why, sizeof t.why); return v; };
    uint32_t one = UINT32_MAX, two = UINT32_MAX;
    const int plain = run(0, often, false, one);
    if (plain == 1) { s.type = one; s.direct = s.cached = {often, true, true}; }
    else {
        const int slow = run(1, rarely, false, two), helped = plain < 0 ? -1 : run(2, often, true, one);
        if (slow == 1) { s.type = two; s.direct = {rarely, false, true}; s.cached = helped == 1 && one == two ? Kind{often, true, false} : s.direct; }
        else if (helped == 1) { s.type = one; s.direct = s.cached = {often, true, false}; }
    }
    LOG("memory used together: %s; often used: %s; rarely: %s; often, helped: %s", !s.good() ? "NOT possible, everything is copied" : s.direct.coherent ? s.direct.cached ? "cached and coherent" : "coherent" : "caches looked after", said[0], said[1], said[2]);
    return s;
}
} // namespace lent
