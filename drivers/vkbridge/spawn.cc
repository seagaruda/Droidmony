// Run Android libvulkan in an ordinary bionic child process, and provide a
// Vulkan timeline semaphore + SYNC_FD fence bridge for display presentation.
#include "wire.h"
#include <android/log.h>
#include <dlfcn.h>
#include <limits.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/wait.h>
#include <jni.h>
#include <new>
#include <atomic>
#include "disp.h"
#include "timeline.h"
#include "say.h"

static int cacheDir = -1;
static pthread_mutex_t cacheLock = PTHREAD_MUTEX_INITIALIZER;
extern "C" JNIEXPORT void JNICALL Java_moe_n4tsu_ash_Main_pipelineCache(JNIEnv* e, jclass, jstring path) {
    const char* name = path ? e->GetStringUTFChars(path, nullptr) : nullptr;
    int fd = name ? open(name, O_CLOEXEC | O_NOFOLLOW | O_DIRECTORY | O_RDONLY) : -1;
    if (name) e->ReleaseStringUTFChars(path, name);
    pthread_mutex_lock(&cacheLock);
    if (cacheDir >= 0) close(cacheDir);
    cacheDir = fd;
    pthread_mutex_unlock(&cacheLock);
}
static int rendererCache(int socket) {
    struct ucred peer{};
    socklen_t size = sizeof peer;
    if (getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &peer, &size) || size != sizeof peer ||
        peer.uid != getuid() || peer.pid <= 0) return -1;
    char file[64], name[32]{};
    snprintf(file, sizeof file, "/proc/%d/comm", peer.pid);
    int fd = open(file, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    auto n = read(fd, name, sizeof name - 1);
    close(fd);
    if (n <= 0 || strcmp(name, "render_service\n")) return -1;
    pthread_mutex_lock(&cacheLock);
    int dir = cacheDir >= 0 ? fcntl(cacheDir, F_DUPFD_CLOEXEC, 7) : -1;
    pthread_mutex_unlock(&cacheLock);
    return dir;
}

// The buffers HarmonyOS draws into were made by the app. A driver that takes no dma-buf gets them from there (lent.h):
// the worker names one by the number of its memory, `lend` (native/screen.cc) sends it.
struct Door { int socket; int (*lend)(uint64_t, int); };
static void* door(void* arg) {
    Door d = *(Door*)arg;
    free(arg);
    for (;;) {
        uint64_t ino = 0;
        ssize_t n;
        do n = recv(d.socket, &ino, sizeof ino, 0); while (n < 0 && errno == EINTR);
        if (n != sizeof ino) break; // the worker has ended
        d.lend(ino, d.socket);
    }
    close(d.socket);
    return nullptr;
}

// The worker's files: 3 the socket of the program of HarmonyOS', 4 the cache's folder, 5 the door to the app's buffers, 6 the log
extern "C" __attribute__((visibility("default"))) void android_vk_spawn(int s, uint64_t version, int (*lend)(uint64_t, int), int log) {
    logFile = log;
    if (version != protocol) {
        WARN("worker not started: the container speaks version %llu of the bridge, the app %llu", (unsigned long long)version, (unsigned long long)protocol);
        return;
    }
    Dl_info info{};
    if (!dladdr((void*)android_vk_spawn, &info) || !info.dli_fname) { WARN("worker not started: own library not found"); return; }
    const char* slash = strrchr(info.dli_fname, '/');
    if (!slash || info.dli_fname[0] != '/') { WARN("worker not started: no folder in %s", info.dli_fname); return; }
    char exe[PATH_MAX];
    if (snprintf(exe, sizeof exe, "%.*s/libandroidvk.so", int(slash - info.dli_fname), info.dli_fname) >= (int)sizeof exe) { WARN("worker not started: path too long"); return; }
    posix_spawn_file_actions_t actions;
    if (int e = posix_spawn_file_actions_init(&actions)) { WARN("worker not started: %s", strerror(e)); return; }
    int pair[2] = {-1, -1};
    if (lend && socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) { WARN("no door for buffers: %s", strerror(errno)); pair[0] = pair[1] = -1; }
    char arg1[] = "--fd", arg2[] = "3", argCache[] = "--cache", argBuffers[] = "--buffers", argLog[] = "--log", path[] = "PATH=/system/bin", root[] = "ANDROID_ROOT=/system", data[] = "ANDROID_DATA=/data";
    char* args[8] = {exe, arg1, arg2};
    char* env[] = {path, root, data, nullptr}; // a vendor's libraries may ask for the last two
    int count = 3, r = 0, given[4] = {fcntl(s, F_DUPFD_CLOEXEC, 7), rendererCache(s), pair[1] < 0 ? -1 : fcntl(pair[1], F_DUPFD_CLOEXEC, 7), log < 0 ? -1 : fcntl(log, F_DUPFD_CLOEXEC, 7)};
    char* const flags[4] = {nullptr, argCache, argBuffers, argLog};
    if (given[0] < 0) r = errno;
    for (int i = 0; i < 4 && !r; i++) {
        if (given[i] < 0) continue;
        int e = posix_spawn_file_actions_adddup2(&actions, given[i], 3 + i);
        if (e && !i) r = e;
        else if (!e && i) args[count++] = flags[i];
    }
    pid_t child = 0;
    if (!r) r = posix_spawn(&child, exe, &actions, nullptr, args, env);
    posix_spawn_file_actions_destroy(&actions);
    for (int fd : given) if (fd >= 0) close(fd);
    if (pair[1] >= 0) close(pair[1]);
    if (pair[0] >= 0) {
        auto* d = r ? nullptr : (Door*)malloc(sizeof(Door));
        pthread_t t;
        if (d) *d = {pair[0], lend};
        if (!d || pthread_create(&t, nullptr, door, d)) { free(d); close(pair[0]); }
        else pthread_detach(t);
    }
    int status = 0;
    if (!r) while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    if (r) WARN("worker %s not started: %s", exe, strerror(r));
    else if (WIFSIGNALED(status)) WARN("worker %d ended by signal %d", child, WTERMSIG(status));
    else if (status) WARN("worker %d ended with code %d", child, WEXITSTATUS(status));
}

// The rows of a linear image are multiples of so many bytes. HarmonyOS' video pictures have to lie like that (drivers/display/gralloc.cc), as nobody can tell the driver how they do
// The same of the place where the second plane of one begins (`second`): the Maleoon has it at multiples of 4096 bytes, and reads it there whatever lies there
static uint32_t rowsOf(VkPhysicalDevice gpu, uint32_t& second) {
    float one = 1;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &one};
    VkDeviceCreateInfo c{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    c.queueCreateInfoCount = 1; c.pQueueCreateInfos = &q;
    VkDevice d{};
    if (VkResult r = vkCreateDevice(gpu, &c, nullptr, &d)) { WARN("rows of linear images: no device (%d)", r); return 64; }
    VkFormatProperties about[2]{};
    auto row = [&](VkFormat f, uint32_t width, uint32_t height = 64, VkDeviceSize* plane = nullptr, VkDeviceSize* whole = nullptr) {
        VkImageCreateInfo i{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        i.imageType = VK_IMAGE_TYPE_2D; i.format = f; i.extent = {width, height, 1}; i.mipLevels = i.arrayLayers = 1;
        i.samples = VK_SAMPLE_COUNT_1_BIT; i.tiling = VK_IMAGE_TILING_LINEAR; i.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
        VkImage image{};
        if (vkCreateImage(d, &i, nullptr, &image)) return 0u;
        VkImageSubresource s{VkImageAspectFlags(f == VK_FORMAT_G8_B8R8_2PLANE_420_UNORM ? VK_IMAGE_ASPECT_PLANE_0_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 0};
        VkSubresourceLayout l{}, other{};
        vkGetImageSubresourceLayout(d, image, &s, &l);
        if (plane) { s.aspectMask = VK_IMAGE_ASPECT_PLANE_1_BIT; vkGetImageSubresourceLayout(d, image, &s, &other); *plane = other.offset - l.offset; }
        if (whole) { VkMemoryRequirements need{}; vkGetImageMemoryRequirements(d, image, &need); *whole = need.alignment; }
        vkDestroyImage(d, image, nullptr);
        return uint32_t(l.rowPitch);
    };
    constexpr VkFormat formats[] = {VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, VK_FORMAT_R8_UNORM};
    uint32_t step[2]{}, small[2]{};
    for (int i = 0; i < 2; i++) {
        vkGetPhysicalDeviceFormatProperties(gpu, formats[i], &about[i]);
        if (!(about[i].linearTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) continue;
        const uint32_t full = row(formats[i], 4096), next = row(formats[i], 4098); // a row that is full, and one with a little more
        small[i] = row(formats[i], 270);
        if (full && next > full) step[i] = next - full;
    }
    // all places of the second plane together: their lowest bit is what they are multiples of
    VkDeviceSize places = 0, alone = 0;
    if (step[0]) for (uint32_t h = 2; h <= 32; h += 2) { VkDeviceSize at = 0; row(formats[0], 270, h, &at); places |= at; }
    row(VK_FORMAT_R8G8_UNORM, 135, 64, nullptr, &alone); // the colours as a picture of their own, as OpenGL takes them
    const VkDeviceSize round = places ? places & -places : alone;
    second = round <= 4096 && !(round & (round - 1)) ? uint32_t(round) : 0;
    vkDestroyDevice(d, nullptr);
    LOG("the second plane of a linear image: at multiples of %llu, as one of its own at multiples of %llu", (unsigned long long)(places & -places), (unsigned long long)alone);
    LOG("rows of linear images: multiples of %u for video (features %x, optimal %x), of %u for bytes (features %x); 270 wide: %u, %u", step[0], about[0].linearTilingFeatures, about[0].optimalTilingFeatures, step[1], about[1].linearTilingFeatures, small[0], small[1]);
    const uint32_t s = step[0] ? step[0] : step[1];
    return s && s <= 4096 && !(s & (s - 1)) ? s : 64;
}
// Whether Android's driver takes buffers of Android's, but no dma-bufs: 0 if not, else its rows, and the places of a second plane (rowsOf)
extern "C" __attribute__((visibility("default"))) int android_vk_lent(uint32_t* second) {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ic.pApplicationInfo = &app;
    VkInstance instance{};
    if (vkCreateInstance(&ic, nullptr, &instance)) return 0;
    VkPhysicalDevice gpu{};
    uint32_t n = 1, count = 0, row = 0;
    bool buffers = false, dmabuf = false;
    if (vkEnumeratePhysicalDevices(instance, &n, &gpu) >= 0 && n && !vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr) && count) {
        auto* all = (VkExtensionProperties*)calloc(count, sizeof(VkExtensionProperties));
        if (all && vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, all) >= 0)
            for (uint32_t i = 0; i < count; i++) {
                buffers |= !strcmp(all[i].extensionName, "VK_ANDROID_external_memory_android_hardware_buffer");
                dmabuf |= !strcmp(all[i].extensionName, "VK_EXT_external_memory_dma_buf");
            }
        free(all);
        if (buffers && !dmabuf) row = rowsOf(gpu, *second);
    }
    vkDestroyInstance(instance, nullptr);
    return int(row);
}

struct AndroidDisplay : DTimeline {
    DisplayTimeline timeline;
    pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    std::atomic<unsigned> refs{1};
    uint64_t released = 0;
    bool failed = false;

    static void drop(DTimeline* base) {
        auto* a = static_cast<AndroidDisplay*>(base);
        if (--a->refs) return;
        a->timeline.closeDevice();
        pthread_mutex_destroy(&a->lock);
        free(a);
    }
    static int queue(DTimeline* base, u64 seq) {
        auto* a = static_cast<AndroidDisplay*>(base);
        pthread_mutex_lock(&a->lock);
        int fd = -1;
        if (!a->failed && seq == a->timeline.submitted + 1) fd = a->timeline.pending(seq);
        if (fd < 0) a->failed = true;
        else ++a->refs;
        pthread_mutex_unlock(&a->lock);
        return fd;
    }
    static bool complete(DTimeline* base, u64 seq, bool ok) {
        auto* a = static_cast<AndroidDisplay*>(base);
        pthread_mutex_lock(&a->lock);
        auto& t = a->timeline;
        if (!ok || seq <= t.done || seq - t.done > 16) a->failed = true;
        if (!a->failed) {
            a->released |= 1ull << (seq - t.done - 1);
            auto advance = t.done;
            while (a->released & 1) { advance++; a->released >>= 1; }
            if (advance > t.done && !t.signal(advance)) a->failed = true;
        }
        bool result = !a->failed;
        pthread_mutex_unlock(&a->lock);
        drop(base);
        return result;
    }
};

extern "C" __attribute__((visibility("default"))) DTimeline* android_vk_timeline() {
    auto* mem = calloc(1, sizeof(AndroidDisplay));
    if (!mem) return nullptr;
    auto* a = new(mem) AndroidDisplay;
    a->enqueue = AndroidDisplay::queue;
    a->release = AndroidDisplay::complete;
    a->detach = AndroidDisplay::drop;
    if (!a->timeline.init()) { AndroidDisplay::drop(a); return nullptr; }
    return a;
}
