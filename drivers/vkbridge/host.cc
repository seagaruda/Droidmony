// Runs as an ordinary Android child with its own Vulkan loader. The peer
// sends typed IDs. It never supplies native handles, addresses or callbacks.
#define VK_USE_PLATFORM_ANDROID_KHR
#include "wire.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>
#include <stdio.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/resource.h>

#include "say.h"
#include "cache.h"
#include "lent.h"
#include "handles.h"
static CompositorCache cache;
static bool extension(const char*, bool);

struct Object {
    uint64_t value;
    Kind kind;
    VkInstance instance;
    VkDevice device;
    uint64_t pool;
};
static std::mutex objectLock;
static std::atomic<uint64_t> dispatchGeneration{1};
static HandleTable<Object> objects;
static void dropChildren(Kind kind, uint64_t pool, VkDevice d, VkInstance i) {
    std::lock_guard guard(objectLock);
    objects.drop([&](const Object& o) {
        return o.instance == i && (!d || o.device == d) &&
               (kind == K_Unknown || (o.kind == kind && o.pool == pool));
    });
}

struct HeapAllocReq { uint64_t len; uint32_t fd, fd_flags; uint64_t heap_flags; };
static int dmaHeapAlloc(size_t bytes) {
    static int heap = -2;
    if (heap == -2) heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (heap < 0) return -1;
    HeapAllocReq req{(bytes + 4095) & ~size_t(4095), 0, O_RDWR | O_CLOEXEC, 0};
    if (ioctl(heap, _IOWR('H', 0, HeapAllocReq), &req) != 0) return -1;
    return (int)req.fd;
}
static bool hasDmaHeap() {
    static int ok = -1;
    if (ok < 0) {
        int fd = dmaHeapAlloc(4096);
        ok = fd >= 0 ? 1 : 0;
        if (fd >= 0) close(fd);
    }
    return ok == 1;
}

enum class DirectMode : uint8_t { None, HostPtr, DmaBuf, Lent }; // Lent: buffers of Android's (lent.h)
struct MemConfig {
    uint32_t vendorID = 0;
    uint32_t nativeCount = 0;
    uint32_t coherentMask = 0;
    uint32_t nativeCached = UINT32_MAX;
    uint32_t nativeCoherent = UINT32_MAX;
    uint32_t directCached = UINT32_MAX;
    uint32_t directCoherent = UINT32_MAX;
    VkDeviceSize atomSize = 64;
    DirectMode directMode = DirectMode::None;
    bool cachedIsDeviceLocal = false;
    bool cachedIsCoherent = false;
    bool lent = false;            // the driver takes Android's buffers, but no dma-bufs
    uint32_t visibleMask = 0;
    lent::Shared shared;
    bool passes = false;          // the driver knows render passes only (passes.h)
    bool feedback = true;         // and transform feedback
    bool old = false;             // it is of Vulkan 1.2 or before, and may not be asked about later formats
    bool hdrAstc = false;
    bool apart = false;           // the planes of a linear video picture may be bound one by one
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID describe = nullptr; // of a device
};
constexpr uint32_t huawei = 0x19e5;

static std::mutex configLock;
static std::unordered_map<VkPhysicalDevice, MemConfig> physConfigs;
static std::unordered_map<VkDevice, MemConfig> devConfigs;

static MemConfig probePhysical(VkPhysicalDevice pd) {
    static std::mutex once;
    std::lock_guard first(once);
    {
        std::lock_guard g(configLock);
        auto it = physConfigs.find(pd);
        if (it != physConfigs.end()) return it->second;
    }
    MemConfig cfg{};
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    cfg.nativeCount = mp.memoryTypeCount;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        auto f = mp.memoryTypes[i].propertyFlags;
        if (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) cfg.coherentMask |= 1u << i;
        if (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) cfg.visibleMask |= 1u << i;
        bool hv = (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
        bool dl = (f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
        if (hv && (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) {
            if (cfg.nativeCached == UINT32_MAX || (dl && !cfg.cachedIsDeviceLocal)) {
                cfg.nativeCached = i;
                cfg.cachedIsDeviceLocal = dl;
            }
        }
        if (hv && (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            if (cfg.nativeCoherent == UINT32_MAX ||
                (dl && !(mp.memoryTypes[cfg.nativeCoherent].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))) {
                cfg.nativeCoherent = i;
            }
        }
    }
    if (cfg.nativeCached != UINT32_MAX) {
        cfg.cachedIsCoherent = ((cfg.coherentMask >> cfg.nativeCached) & 1u) != 0;
    }
    uint32_t ec = 0;
    vkEnumerateDeviceExtensionProperties(pd, nullptr, &ec, nullptr);
    std::vector<VkExtensionProperties> exts(ec);
    if (ec) vkEnumerateDeviceExtensionProperties(pd, nullptr, &ec, exts.data());
    auto hasExt = [&](const char* name) {
        for (auto& e : exts) if (!strcmp(e.extensionName, name)) return true;
        return false;
    };

    cfg.lent = lent::door.socket >= 0 && hasExt(lent::needed[0]) && !hasExt(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
    if (cfg.lent && !hasExt(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME) && cfg.nativeCount + 2 <= VK_MAX_MEMORY_TYPES && (cfg.shared = lent::probe(pd)).good()) {
        cfg.directMode = DirectMode::Lent;
        cfg.directCached = cfg.nativeCount;
        cfg.directCoherent = cfg.nativeCount + 1;
    } else if (cfg.nativeCached != UINT32_MAX && cfg.cachedIsDeviceLocal && cfg.nativeCount + 2 <= VK_MAX_MEMORY_TYPES) {
        bool hostExt = hasExt(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
        if (hostExt) {
            VkPhysicalDeviceExternalMemoryHostPropertiesEXT hp{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
            VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &hp};
            vkGetPhysicalDeviceProperties2(pd, &p2);
            if (hp.minImportedHostPointerAlignment && hp.minImportedHostPointerAlignment <= 4096) {
                cfg.directMode = DirectMode::HostPtr;
            }
        }
        if (cfg.directMode == DirectMode::None &&
            hasExt(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) &&
            hasExt(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME) &&
            hasDmaHeap()) {
            cfg.directMode = DirectMode::DmaBuf;
        }
        if (cfg.directMode != DirectMode::None) {
            cfg.directCached = cfg.nativeCount;
            cfg.directCoherent = cfg.nativeCount + 1;
        }
    }

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(pd, &props);
    cfg.vendorID = props.vendorID;
    cfg.passes = props.apiVersion < VK_API_VERSION_1_3 && !hasExt(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) && (props.apiVersion >= VK_API_VERSION_1_2 || hasExt(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME));
    cfg.feedback = hasExt(VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME);
    cfg.old = props.apiVersion < VK_API_VERSION_1_3;
    if (cfg.lent) {
        VkFormatProperties video{};
        vkGetPhysicalDeviceFormatProperties(pd, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, &video);
        cfg.apart = video.linearTilingFeatures & VK_FORMAT_FEATURE_DISJOINT_BIT;
    }
    cfg.hdrAstc = hasExt(VK_EXT_TEXTURE_COMPRESSION_ASTC_HDR_EXTENSION_NAME);
    if (props.limits.nonCoherentAtomSize > 0) cfg.atomSize = props.limits.nonCoherentAtomSize;
    LOG("GPU %s (vendor=0x%x driver=0x%x) api=%u.%u.%u memTypes=%u cached=%u(coh=%d) coherent=%u direct=%d lent=%d passes=%d atom=%llu",
        props.deviceName, props.vendorID, props.driverVersion,
        VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
        VK_VERSION_PATCH(props.apiVersion), cfg.nativeCount, cfg.nativeCached, int(cfg.cachedIsCoherent),
        cfg.nativeCoherent, int(cfg.directMode), int(cfg.lent), int(cfg.passes), (unsigned long long)cfg.atomSize);
    if (cfg.lent) {
        auto& l = props.limits;
        LOG("limits: sets %u, push constants %u, image %u, allocations %u, input attachments %u, samples %x", l.maxBoundDescriptorSets, l.maxPushConstantsSize, l.maxImageDimension2D, l.maxMemoryAllocationCount, l.maxPerStageDescriptorInputAttachments, l.framebufferColorSampleCounts);
        for (uint32_t i = 0; i < mp.memoryTypeCount; i++) LOG("memory type %u: flags %x, heap %u of %llu MB", i, mp.memoryTypes[i].propertyFlags, mp.memoryTypes[i].heapIndex, (unsigned long long)(mp.memoryHeaps[mp.memoryTypes[i].heapIndex].size >> 20));
        // A bit for each, in the order Vulkan's headers have them
        auto bits = [](const VkBool32* first, const VkBool32* last) { unsigned long long v = 0; for (auto* p = first; p <= last; p++) if (*p) v |= 1ull << (p - first); return v; };
        VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
        VkPhysicalDeviceFeatures2 f10{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, props.apiVersion >= VK_API_VERSION_1_2 ? &f11 : nullptr};
        vkGetPhysicalDeviceFeatures2(pd, &f10);
        LOG("features: %llx, 1.1: %llx, 1.2: %llx", bits(&f10.features.robustBufferAccess, &f10.features.inheritedQueries), bits(&f11.storageBuffer16BitAccess, &f11.shaderDrawParameters), bits(&f12.samplerMirrorClampToEdge, &f12.subgroupBroadcastDynamicId));
        std::string forms;
        for (auto f : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R5G6B5_UNORM_PACK16, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16}) {
            VkFormatProperties p{};
            vkGetPhysicalDeviceFormatProperties(pd, f, &p);
            char one[64];
            snprintf(one, sizeof one, " %d %x/%x", int(f), p.optimalTilingFeatures, p.linearTilingFeatures);
            forms += one;
        }
        LOG("formats, optimal/linear:%s", forms.c_str());
        std::string all;
        for (auto& e : exts) all += std::string(" ") + (e.extensionName + (strncmp(e.extensionName, "VK_", 3) ? 0 : 3));
        for (size_t at = 0; at < all.size(); at += 600) LOG("extensions:%s", all.substr(at, 600).c_str());
    }

    std::lock_guard g(configLock);
    physConfigs[pd] = cfg;
    return cfg;
}

// PowerVR D-Series workarounds (vendorID == 0x1010):
// 1. PowerVR's SPIR-V compiler (libufwriter.so) enters an infinite loop in SpvEntryPoint::replaceRef
//    when a shader emits two OpExecutionModeId FPFastMathDefault entries (fp16 + fp32), which Mesa Zink
//    does whenever VK_KHR_shader_float_controls2 is exposed.
// 2. PowerVR DXT 26.1@6967606 aborts in vkCreateGraphicsPipelines when compiling multisample
//    OpColorAttachmentReadEXT + SampleId shaders (VK_EXT_shader_tile_image).
static bool hideDeviceExtension(VkPhysicalDevice gpu, const char* name) {
    if (!gpu || !name) return false;
    if (probePhysical(gpu).vendorID != 0x1010) return false;
    return !strcmp(name, "VK_KHR_shader_float_controls2") ||
           !strcmp(name, "VK_EXT_shader_tile_image");
}
static MemConfig configOf(VkDevice d) {
    std::lock_guard g(configLock);
    auto it = devConfigs.find(d);
    return it != devConfigs.end() ? it->second : MemConfig{};
}

struct Pages {
    int fd = -1;
    uint64_t size = 0;
    void* cpu = MAP_FAILED;
    AHardwareBuffer* buffer = nullptr;
    bool makeShared(uint64_t n, uint64_t use, bool seen) { // seen: this program has to look after its caches (lent::help)
        buffer = lent::bytes(n, use);
        int file = lent::memoryOf(buffer, n);
        fd = file < 0 ? -1 : fcntl(file, F_DUPFD_CLOEXEC, 3);
        size = n;
        if (seen && fd >= 0) cpu = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        return fd >= 0 && (!seen || cpu != MAP_FAILED);
    }
    bool makeMemfd(uint64_t n) {
        if (!n || n > (2ull << 30)) return false;
        size = n;
        fd = sharedPages("msh-mapped", n);
        if (fd < 0) return false;
        cpu = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        return cpu != MAP_FAILED;
    }
    bool makeDmaBuf(uint64_t n) {
        if (!n || n > (2ull << 30)) return false;
        size = (n + 4095) & ~uint64_t(4095);
        fd = dmaHeapAlloc(size);
        return fd >= 0;
    }
    ~Pages() {
        if (cpu != MAP_FAILED) munmap(cpu, size);
        if (fd >= 0) close(fd);
        if (buffer) AHardwareBuffer_release(buffer);
    }
};

struct Allocation {
    VkDevice device = VK_NULL_HANDLE;
    uint64_t size = 0, offset = 0, length = 0;
    uint64_t allocBytes = 0;
    VkDeviceSize atomSize = 64;
    uint32_t type = 0;
    bool isDirect = false;
    bool isDirectCoherent = false;
    bool isNativeCoherent = false;
    bool backingCoherent = false;
    bool isLent = false; // a buffer of Android's: this program does not map it, `gpu` only says that the other side has
    void* gpu = nullptr;
    std::unique_ptr<Pages> pages;
    bool direct() const { return isDirect; }
    bool automatic() const { return isDirectCoherent || (!isDirect && isNativeCoherent); }
    VkMappedMemoryRange alignedRange(VkDeviceMemory mem) const {
        VkDeviceSize atom = atomSize ? atomSize : 64;
        VkDeviceSize total = allocBytes ? allocBytes : size;
        VkDeviceSize beg = (offset / atom) * atom;
        VkDeviceSize rawEnd = offset + length;
        VkDeviceSize rem = rawEnd % atom;
        VkDeviceSize end = rem ? (rawEnd + (atom - rem)) : rawEnd;
        VkMappedMemoryRange r{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        r.memory = mem;
        r.offset = beg;
        r.size = end >= total ? VK_WHOLE_SIZE : (end - beg);
        return r;
    }
    void copy(bool upload, VkDeviceSize start = 0, VkDeviceSize bytes = VK_WHOLE_SIZE) {
        if (isDirect || !gpu || !pages || pages->cpu == MAP_FAILED || start >= offset + length) return;
        auto end = bytes > size - start ? size : start + bytes;
        auto from = std::max(start, offset), to = std::min(end, offset + length);
        if (from >= to) return;
        auto* a = (uint8_t*)pages->cpu + (from - offset);
        auto* b = (uint8_t*)gpu + (from - offset);
        if (upload) memcpy(b, a, to - from); else memcpy(a, b, to - from);
    }
};
static std::mutex memoryLock;
static std::unordered_map<VkDeviceMemory, Allocation> allocations;

struct Wire : Cursor {
    struct Output { size_t offset, size; };
    struct Pointer { void* field; void* old; };
    struct Handles { uint64_t* addr; size_t count; Kind kind; uint32_t* bound; };
    std::vector<Output> outputs;
    std::vector<Pointer> pointers;
    std::vector<Handles> handles;
    std::vector<uint64_t> removed;
    std::vector<const char*> enabled;
    uint8_t* shared = nullptr;
    VkInstance instance = nullptr;
    VkDevice device = nullptr;
    VkPhysicalDevice physical = nullptr;
    uint64_t parent = 0;
    Files request, reply;
    unsigned taken = 0, consumeMask = 0;
    unsigned op = 0;
    int* outFile = nullptr;
    uint64_t transfer = 0;
    bool absolute = false;
    VkExternalMemoryBufferCreateInfo hostBuffer{};
    VkImportMemoryHostPointerInfoEXT importedHost{};
    VkImportMemoryFdInfoKHR importedFd{};
    int pendingImportFd = -1;
    bool wantsLent = false; // the image that is being made is for a buffer of the app's
    struct { uint32_t planes; VkSubresourceLayout at[2]; } laid{}; // and that buffer lies like this, if HarmonyOS' side said so
    MemConfig config; // of configured
    VkDevice configured = nullptr;
    uint64_t configuredAt = 0;
    const MemConfig& about() { // the same as configOf(device), for commands
        auto now = dispatchGeneration.load(std::memory_order_acquire);
        if (configured != device || configuredAt != now) { config = configOf(device); configured = device; configuredAt = now; }
        return config;
    }
    Allocation created;
    uint64_t packets = 0, calls = 0, submits = 0;
    void begin(unsigned cmd) {
        op = cmd;
        instance = nullptr; device = nullptr; physical = nullptr; parent = 0;
        outputs.clear(); pointers.clear(); handles.clear(); removed.clear(); enabled.clear();
        consumeMask = 0; outFile = nullptr; depth = 0; pendingImportFd = -1; wantsLent = false;
        ++calls;
    }
    void* block(void* field, size_t count, size_t stride, bool output) {
        if (!more(field)) return nullptr;
        if (!count) { assign(field, nullptr); return nullptr; }
        if (!stride || count > capacity / stride) { ok = false; return nullptr; }
        auto off = pos;
        auto size = count * stride;
        void* p = take(size);
        if (!p) return nullptr;
        if (!outputs.empty()) pointers.push_back({field, pointer(field)});
        assign(field, p);
        if (output) outputs.push_back({off, size});
        return p;
    }
    VkStructureType peek(void*) {
        if (!ok || pos + sizeof(VkStructureType) > limit) { ok = false; return VK_STRUCTURE_TYPE_MAX_ENUM; }
        return *reinterpret_cast<VkStructureType*>(base + pos);
    }
    bool skip(void*) { ok = false; return false; }
    void string(void* field) {
        if (!more(field)) return;
        auto* n = (uint64_t*)take(8);
        if (!n || !*n || *n > 65536) { ok = false; return; }
        auto* s = (char*)block(field, *n, 1, false);
        if (!s || s[*n - 1]) ok = false;
    }
    template<class T> void handle(T& h, Kind k, bool) {
        if (!h || !ok) return;
        auto id = (uint64_t)h;
        auto* it = objects.get(id);
        if (!it || it->kind != k) {
            WARN("invalid %u id %llu in %s", unsigned(k), (unsigned long long)id, opNames[op]);
            ok = false; h = nullptr; return;
        }
        const auto& o = *it;
        if ((instance && instance != o.instance) || (device && o.device && device != o.device)) {
            ok = false; h = nullptr; return;
        }
        instance = o.instance;
        if (o.device) device = o.device;
        if (k == K_PhysicalDevice) physical = (VkPhysicalDevice)o.value;
        if ((op == OP_FreeCommandBuffers && k == K_CommandBuffer) ||
            (op == OP_FreeDescriptorSets && k == K_DescriptorSet)) removeLater(id);
        h = (T)o.value;
    }
    void removeLater(uint64_t id) { if (id) removed.push_back(id); }
    template<class T> void returnHandles(T* p, size_t n, Kind k, bool) {
        memset(p, 0, n * sizeof(T));
        handles.push_back({(uint64_t*)p, n, k, nullptr});
    }
    void group(uint32_t& count, VkPhysicalDevice* p) {
        memset(p, 0, sizeof(*p) * VK_MAX_DEVICE_GROUP_SIZE);
        handles.push_back({(uint64_t*)p, VK_MAX_DEVICE_GROUP_SIZE, K_PhysicalDevice, &count});
    }
    uint64_t newHandle(uint64_t value, Kind k) {
        if (!value) return 0;
        if (k == K_PhysicalDevice || k == K_Queue) {
            auto found = objects.find([&](const Object& o) {
                return o.kind == k && o.value == value && o.instance == instance && o.device == device;
            });
            if (found) return found;
        }
        auto id = objects.add(Object{value, k, k == K_Instance ? (VkInstance)value : instance,
                                     k == K_Device ? (VkDevice)value : device, parent});
        if (!id) ok = false;
        return id;
    }
    void inFd(int& fd, bool consume) {
        if (fd < 0) return;
        if (taken >= request.count) { ok = false; return; }
        if (consume) consumeMask |= 1u << taken;
        fd = request.fds[taken++];
    }
    void outFd(void* field) {
        outFile = (int*)block(field, 1, sizeof(int), false);
        if (outFile) *outFile = -1;
    }
    uint64_t lastGeneration = 0;
    VkDevice lastDevice = nullptr;
    VkInstance lastInstance = nullptr;
    PFN_vkVoidFunction procs[OP_Count]{};
    PFN_vkVoidFunction function(const char* name, const char* alias) {
        auto generation = dispatchGeneration.load(std::memory_order_acquire);
        if (generation != lastGeneration || device != lastDevice || instance != lastInstance) {
            memset(procs, 0, sizeof procs);
            lastGeneration = generation; lastDevice = device; lastInstance = instance;
        }
        if (procs[op]) return procs[op];
        auto find = [&](const char* s) {
            return device ? vkGetDeviceProcAddr(device, s) : vkGetInstanceProcAddr(instance, s);
        };
        auto p = find(name);
        procs[op] = !p && alias ? find(alias) : p;
        return procs[op];
    }
    // The driver has no such call. A command cannot say no: if it did, all that follows it in its command buffer would be lost, the end as well, and zink takes the device for lost then and never draws again. So only the command is left out
    int64_t missing(unsigned i) {
        static std::atomic<unsigned> often[OP_Count];
        const unsigned n = ++often[i];
        if (n <= 3) WARN("entry unavailable %s", opNames[i]); else if (!(n & (n - 1))) WARN("entry unavailable %s (%u times by now)", opNames[i], n);
        return strncmp(opNames[i], "vkCmd", 5) ? VK_ERROR_EXTENSION_NOT_PRESENT : VK_SUCCESS;
    }
    VkResult extensions(VkPhysicalDevice gpu, const char* layer, uint32_t* n, VkExtensionProperties* dst) {
        if (!n) return VK_ERROR_INITIALIZATION_FAILED;
        if (layer) return VK_ERROR_LAYER_NOT_PRESENT;
        auto enumerate = [&](uint32_t* p, VkExtensionProperties* e) {
            return gpu ? vkEnumerateDeviceExtensionProperties(gpu, nullptr, p, e) :
                         vkEnumerateInstanceExtensionProperties(nullptr, p, e);
        };
        uint32_t count = 0;
        auto r = enumerate(&count, nullptr); if (r) return r;
        std::vector<VkExtensionProperties> orig(count);
        if ((r = enumerate(&count, orig.data()))) return r;
        unsigned returned = 0;
        for (auto& prop : orig) if (extension(prop.extensionName, gpu != VK_NULL_HANDLE) && !hideDeviceExtension(gpu, prop.extensionName)) {
            if (dst && returned >= *n) return VK_INCOMPLETE;
            if (dst) dst[returned] = prop;
            ++returned;
        }
        std::vector<const char*> ours; // what this program does for the driver
        if (gpu && probePhysical(gpu).lent) ours.assign(std::begin(lent::promised), std::end(lent::promised));
        if (gpu && probePhysical(gpu).passes) ours.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
        for (auto* name : ours) {
            if (dst && returned >= *n) return VK_INCOMPLETE;
            if (dst) { dst[returned] = {}; strcpy(dst[returned].extensionName, name); dst[returned].specVersion = 1; }
            ++returned;
        }
        *n = returned;
        return VK_SUCCESS;
    }
    void finish(int64_t r) {
        if (!r) {
            for (unsigned j = 0; j < taken; j++) if (consumeMask & (1u << j)) request.fds[j] = -1;
            if (outFile && *outFile >= 0 && !reply.put(*outFile)) { close(*outFile); ok = false; }
        }
        if (r != VK_SUCCESS && r != VK_INCOMPLETE && r != VK_PIPELINE_COMPILE_REQUIRED) {
            if (r < 0 && r != -11) { // some come with every picture
                static std::atomic<unsigned> often[512];
                const unsigned n = ++often[op & 511];
                if (n <= 12) WARN("%s returned %lld", opNames[op], (long long)r); else if (!(n & (n - 1))) WARN("%s returned %lld (%u times by now)", opNames[op], (long long)r, n);
            }
            return;
        }
        if (!handles.empty() || !removed.empty()) {
            std::lock_guard guard(objectLock);
            for (auto id : removed) objects.erase(id);
            for (auto h : handles) {
                size_t n = h.bound ? std::min<size_t>(*h.bound, h.count) : h.count;
                for (size_t j = 0; j < n; j++) h.addr[j] = newHandle(h.addr[j], h.kind);
            }
        }
        for (auto& p : pointers) assign(p.field, p.old);
        for (auto& out : outputs) memcpy(shared + out.offset, base + out.offset, out.size);
    }
    VkResult map(VkDevice d, VkDeviceMemory mem, VkDeviceSize off, VkDeviceSize size, VkMemoryMapFlags flags) {
        std::lock_guard guard(memoryLock);
        auto it = allocations.find(mem);
        if (it == allocations.end()) return VK_ERROR_MEMORY_MAP_FAILED;
        auto& a = it->second;
        if (a.device != d || a.gpu || off >= a.size) return VK_ERROR_MEMORY_MAP_FAILED;
        if (size == VK_WHOLE_SIZE) size = a.size - off;
        if (!size || size > a.size - off) return VK_ERROR_MEMORY_MAP_FAILED;
        if (!a.direct()) {
            a.pages = std::make_unique<Pages>();
            if (!a.pages->makeMemfd(size)) return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        int f = fcntl(a.pages->fd, F_DUPFD_CLOEXEC, 3);
        if (f < 0) return VK_ERROR_TOO_MANY_OBJECTS;
        void* p = nullptr;
        // Map the whole direct allocation on the host so atom-aligned flush/invalidate ranges stay inside the mapped span.
        auto r = a.isLent ? VK_SUCCESS : a.direct() ? vkMapMemory(d, mem, 0, VK_WHOLE_SIZE, flags, &p)
                            : vkMapMemory(d, mem, off, size, flags, &p);
        if (a.isLent) p = a.pages.get();
        if (r || !reply.put(f)) {
            close(f);
            if (!r && !a.isLent) vkUnmapMemory(d, mem);
            return r ? r : VK_ERROR_MEMORY_MAP_FAILED;
        }
        a.offset = off; a.length = size; a.gpu = p;
        if (a.isLent) {
            if (!a.backingCoherent) lent::help(a.pages->fd, a.pages->cpu, a.offset, a.length, true);
        } else if (a.isDirectCoherent) {
            if (!a.backingCoherent) {
                auto range = a.alignedRange(mem);
                vkInvalidateMappedMemoryRanges(d, 1, &range);
            }
        } else {
            a.copy(false);
        }
        transfer = size; absolute = a.direct();
        return VK_SUCCESS;
    }
    void unmap(VkDeviceMemory mem) {
        std::lock_guard guard(memoryLock);
        auto it = allocations.find(mem);
        if (it == allocations.end()) return;
        auto& a = it->second;
        if (a.isLent) {
            if (a.gpu && !a.backingCoherent) lent::help(a.pages->fd, a.pages->cpu, a.offset, a.length, false);
        } else if (a.isDirectCoherent && a.gpu) {
            if (!a.backingCoherent) {
                auto range = a.alignedRange(mem);
                vkFlushMappedMemoryRanges(a.device, 1, &range);
            }
        } else if (a.automatic()) {
            a.copy(true);
        }
        a.gpu = nullptr;
        if (!a.direct()) a.pages.reset();
    }
    void ranges(bool upload, uint32_t n, const VkMappedMemoryRange* p) {
        std::lock_guard guard(memoryLock);
        for (unsigned j = 0; j < n; j++) {
            auto it = allocations.find(p[j].memory);
            if (it != allocations.end()) it->second.copy(upload, p[j].offset, p[j].size);
        }
    }
    void sync(bool upload) {
        std::lock_guard guard(memoryLock);
        VkMappedMemoryRange batch[64];
        uint32_t nb = 0;
        for (auto& [mem, a] : allocations) {
            if (device != a.device || !a.gpu || !a.automatic()) continue;
            if (a.direct()) {
                if (a.backingCoherent) continue;
                if (a.isLent) { lent::help(a.pages->fd, a.pages->cpu, a.offset, a.length, !upload); continue; }
                batch[nb++] = a.alignedRange(mem);
                if (nb == 64) {
                    if (upload) vkFlushMappedMemoryRanges(device, nb, batch);
                    else vkInvalidateMappedMemoryRanges(device, nb, batch);
                    nb = 0;
                }
            } else {
                a.copy(upload);
            }
        }
        if (nb) {
            if (upload) vkFlushMappedMemoryRanges(device, nb, batch);
            else vkInvalidateMappedMemoryRanges(device, nb, batch);
        }
    }
};
#include "walk.inc"

template<class T> static bool decode(Wire& w, T& args) {
    std::lock_guard guard(objectLock);
    walk(w, args, false);
    return w.ok;
}

template<class T> static void before(Wire&, T&) {}
template<class T> static void after(Wire&, T&, int64_t) {}
// Answers a call without the driver, where it returns true
template<class T> static bool instead(Wire&, T&, int64_t&) { return false; }
static void clamp(VkPhysicalDeviceProperties& p) {
    p.apiVersion = std::min(p.apiVersion, (uint32_t)VK_API_VERSION_1_3);
}
// HarmonyOS is made for HUAWEI's GPU with HUAWEI's own driver for HarmonyOS, and may count on what only that one has. It is not told whose GPU this is, but one that it has been seen to work with over the bridge.
// The name has to fit the number: of a 0x1010 that is not called "PowerVR ?-Series" the web engine takes no Vulkan, and if it is told to draw with that (Settings.WEB) it ends at once.
static constexpr uint32_t told(uint32_t vendor) { return vendor == huawei ? 0x1010 : vendor; }
static void mask(VkPhysicalDeviceProperties& p) {
    if (p.vendorID != huawei) return;
    p.vendorID = told(huawei);
    char number[16]{};
    unsigned n = 0;
    for (const char* c = p.deviceName; *c && n < 15; c++) if (*c >= '0' && *c <= '9') number[n++] = *c;
    snprintf(p.deviceName, sizeof p.deviceName, "PowerVR D-Series (Android GPU %s)", number);
}
static void after(Wire&, AGetPhysicalDeviceProperties& a, int64_t) { clamp(*a.pProperties); mask(*a.pProperties); }
static void after(Wire&, AGetPhysicalDeviceProperties2& a, int64_t) { clamp(a.pProperties->properties); mask(a.pProperties->properties); }
// A pipeline cache begins with the vendor's number, by which programs know whether it is still theirs
static void vendorOf(const void* cache, size_t n, uint32_t from, uint32_t to) {
    uint32_t v;
    if (!cache || n < 16) return;
    memcpy(&v, (const uint8_t*)cache + 8, 4);
    if (v == from) memcpy((uint8_t*)cache + 8, &to, 4);
}
static void after(Wire&, AGetPipelineCacheData& a, int64_t r) { if (r >= 0 && a.pDataSize) vendorOf(a.pData, *a.pDataSize, huawei, told(huawei)); }
static void after(Wire&, AGetPhysicalDeviceFeatures2& a, int64_t) {
    if (a.pFeatures && probePhysical(a.physicalDevice).passes)
        if (auto* d = lent::find<VkPhysicalDeviceDynamicRenderingFeatures>(a.pFeatures->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES)) d->dynamicRendering = VK_TRUE;
    if (!a.pFeatures || probePhysical(a.physicalDevice).vendorID != 0x1010) return;
    for (auto* s = (VkBaseOutStructure*)a.pFeatures->pNext; s; s = s->pNext) {
        if ((int)s->sType == 1000528000) { // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT_CONTROLS_2_FEATURES_KHR
            reinterpret_cast<VkPhysicalDeviceShaderFloatControls2FeaturesKHR*>(s)->shaderFloatControls2 = VK_FALSE;
        } else if ((int)s->sType == 1000395000) { // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TILE_IMAGE_FEATURES_EXT
            auto* ti = reinterpret_cast<VkPhysicalDeviceShaderTileImageFeaturesEXT*>(s);
            ti->shaderTileImageColorReadAccess = VK_FALSE;
            ti->shaderTileImageDepthReadAccess = VK_FALSE;
            ti->shaderTileImageStencilReadAccess = VK_FALSE;
        }
    }
}

static void adjustMemProps(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties& p) {
    auto cfg = probePhysical(pd);
    if (cfg.directMode == DirectMode::None || p.memoryTypeCount != cfg.nativeCount) return;
    if (cfg.directMode == DirectMode::Lent) {
        auto flags = [](const lent::Kind& k, bool promise) { return VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
            (k.cached ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0) | (k.coherent || promise ? VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : 0)); };
        const uint32_t heap = p.memoryTypes[cfg.shared.type].heapIndex;
        p.memoryTypes[cfg.directCached] = {flags(cfg.shared.cached, false), heap};
        p.memoryTypes[cfg.directCoherent] = {flags(cfg.shared.direct, true), heap};
        p.memoryTypeCount = cfg.directCoherent + 1;
        return;
    }
    p.memoryTypes[cfg.directCached] = p.memoryTypes[cfg.nativeCached];
    uint32_t cohSrc = cfg.nativeCoherent != UINT32_MAX ? cfg.nativeCoherent : cfg.nativeCached;
    p.memoryTypes[cfg.directCoherent] = p.memoryTypes[cohSrc];
    p.memoryTypes[cfg.directCoherent].propertyFlags |= VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    p.memoryTypeCount = cfg.directCoherent + 1;
}
static void after(Wire&, AGetPhysicalDeviceMemoryProperties& a, int64_t) {
    adjustMemProps(a.physicalDevice, *a.pMemoryProperties);
}
static void after(Wire&, AGetPhysicalDeviceMemoryProperties2& a, int64_t) {
    adjustMemProps(a.physicalDevice, a.pMemoryProperties->memoryProperties);
}

static void before(Wire& w, ACreateDevice& a) {
    auto cfg = probePhysical(a.physicalDevice);
    uint32_t ec = 0;
    vkEnumerateDeviceExtensionProperties(a.physicalDevice, nullptr, &ec, nullptr);
    std::vector<VkExtensionProperties> avail(ec);
    if (ec) vkEnumerateDeviceExtensionProperties(a.physicalDevice, nullptr, &ec, avail.data());
    auto supported = [&](const char* name) {
        for (auto& e : avail) if (!strcmp(e.extensionName, name)) return true;
        return false;
    };
    auto addUnique = [&](const char* name) {
        for (auto* s : w.enabled) if (!strcmp(s, name)) return;
        w.enabled.push_back(name);
    };
    auto* c = const_cast<VkDeviceCreateInfo*>(a.pCreateInfo);
    for (unsigned j = 0; j < c->enabledExtensionCount; j++) {
        auto* name = c->ppEnabledExtensionNames[j];
        if (name && cfg.lent && lent::isPromised(name)) continue;
        if (name && cfg.passes && !strcmp(name, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)) continue;
        if (!name || !extension(name, true) || hideDeviceExtension(a.physicalDevice, name) || !supported(name)) {
            WARN("unsupported device extension %.100s", name ? name : "(null)");
            w.ok = false;
            return;
        }
        addUnique(name);
    }
    if (cfg.directMode == DirectMode::HostPtr) {
        addUnique(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
    } else if (cfg.directMode == DirectMode::DmaBuf) {
        addUnique(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
        addUnique(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
    }
    if (cfg.lent) for (auto* name : lent::needed) addUnique(name);
    if (cfg.passes) lent::take<void>(c, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    c->flags = 0; // HarmonyOS sets one of HUAWEI's own
    c->enabledExtensionCount = w.enabled.size();
    c->ppEnabledExtensionNames = w.enabled.data();
}
static void after(Wire&, ACreateDevice& a, int64_t r) {
    if (!r && a.pDevice && *a.pDevice) {
        auto cfg = probePhysical(a.physicalDevice);
        if (cfg.lent) cfg.describe = (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(*a.pDevice, "vkGetAndroidHardwareBufferPropertiesANDROID");
        {
            std::lock_guard g(configLock);
            devConfigs[*a.pDevice] = cfg;
        }
        cache.start(a.physicalDevice, *a.pDevice);
    }
}
#include "passes.h"
static void lentGone(VkDevice);
// What is known of a device or an instance goes before itself: the driver gives its address to the next one at once, which another thread may be making
static void before(Wire& w, ADestroyDevice& a) {
    cache.stop(a.device); passes::gone(a.device);
    lentGone(a.device);
    ++dispatchGeneration;
    dropChildren(K_Unknown, 0, a.device, w.instance);
    {
        std::lock_guard g(configLock);
        devConfigs.erase(a.device);
    }
    std::lock_guard guard(memoryLock);
    for (auto it = allocations.begin(); it != allocations.end();) {
        if (it->second.device == a.device) it = allocations.erase(it); else ++it;
    }
}
static void before(Wire& w, ADestroyInstance&) {
    ++dispatchGeneration;
    dropChildren(K_Unknown, 0, nullptr, w.instance);
}
static void before(Wire& w, ACreatePipelineCache& a) {
    if (a.pCreateInfo && configOf(a.device).vendorID == huawei) vendorOf(a.pCreateInfo->pInitialData, a.pCreateInfo->initialDataSize, told(huawei), huawei);
}
static void after(Wire&, ACreatePipelineCache& a, int64_t r) {
    if (!r && a.pPipelineCache && a.pCreateInfo) cache.add(a.device, *a.pPipelineCache, *a.pCreateInfo);
}
static void before(Wire&, ADestroyPipelineCache& a) { cache.remove(a.device, a.pipelineCache); }
static void before(Wire&, ACreateGraphicsPipelines& a) { cache.use(a.device, a.pipelineCache); passes::pipelines(a.device, a.createInfoCount, a.pCreateInfos); }
template<class Stage> static void unmade(const char*, int64_t, uint32_t, const Stage*);
static void after(Wire&, ACreateGraphicsPipelines& a, int64_t r) {
    if (!r) cache.compiled(a.device, a.pipelineCache);
    else if (r < 0 && configOf(a.device).vendorID == huawei) for (uint32_t i = 0; i < a.createInfoCount; i++) if (!a.pPipelines[i]) unmade("graphics", r, a.pCreateInfos[i].stageCount, a.pCreateInfos[i].pStages);
}
static void before(Wire&, ACreateComputePipelines& a) { cache.use(a.device, a.pipelineCache); }
static void after(Wire&, ACreateComputePipelines& a, int64_t r) {
    if (!r) cache.compiled(a.device, a.pipelineCache);
    else if (r < 0 && configOf(a.device).vendorID == huawei) for (uint32_t i = 0; i < a.createInfoCount; i++) if (!a.pPipelines[i]) unmade("compute", r, 1, &a.pCreateInfos[i].stage);
}

static void before(Wire& w, ACreateInstance& a) {
    auto* c = const_cast<VkInstanceCreateInfo*>(a.pCreateInfo);
    for (unsigned j = 0; j < c->enabledExtensionCount; j++) {
        auto* name = c->ppEnabledExtensionNames[j];
        if (!name || !extension(name, false)) { w.ok = false; return; }
    }
    if (c->pApplicationInfo) {
        auto* p = const_cast<VkApplicationInfo*>(c->pApplicationInfo);
        p->apiVersion = VK_API_VERSION_1_3;
    }
}

static bool externalBuf(const VkBufferCreateInfo* p) {
    for (auto* q = (const VkBaseInStructure*)p->pNext; q; q = q->pNext)
        if (q->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO) return true;
    return false;
}
static void hostTypes(VkDevice d, VkMemoryRequirements& r) {
    auto cfg = configOf(d);
    if (cfg.directMode == DirectMode::None) return;
    if (cfg.directMode == DirectMode::Lent) { // what a program never sees stays the driver's own
        if (r.memoryTypeBits >> cfg.shared.type & 1) r.memoryTypeBits = (r.memoryTypeBits & ~cfg.visibleMask) | 1u << cfg.directCached | 1u << cfg.directCoherent;
        return;
    }
    if (r.memoryTypeBits & (1u << cfg.nativeCached))
        r.memoryTypeBits = (1u << cfg.directCached) | (1u << cfg.directCoherent);
}
static void addHost(Wire& w, VkDevice d, const VkBufferCreateInfo* info) {
    if (externalBuf(info)) {
        auto* e = lent::find<VkExternalMemoryBufferCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO);
        if ((e->handleTypes & lent::dmaBuf) && configOf(d).lent) e->handleTypes = lent::androids;
        return;
    }
    auto cfg = configOf(d);
    if (cfg.directMode == DirectMode::None || cfg.directMode == DirectMode::Lent) return;
    auto* c = const_cast<VkBufferCreateInfo*>(info);
    VkExternalMemoryHandleTypeFlags ht = cfg.directMode == DirectMode::HostPtr
        ? VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT
        : VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    w.hostBuffer = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, c->pNext, ht};
    c->pNext = &w.hostBuffer;
}
static void before(Wire& w, ACreateBuffer& a) { addHost(w, a.device, a.pCreateInfo); }
static void before(Wire& w, AGetDeviceBufferMemoryRequirements& a) { addHost(w, a.device, a.pInfo->pCreateInfo); }

static void after(Wire& w, ACreateBuffer& a, int64_t result) {
    auto& out = exchangeAt(w.shared).requirements;
    out.kind = RequirementResult::None;
    if (result || !a.pBuffer || !*a.pBuffer || !a.pCreateInfo || a.pCreateInfo->flags) return;
    bool plain = !a.pCreateInfo->pNext ||
                 (a.pCreateInfo->pNext == &w.hostBuffer && !w.hostBuffer.pNext);
    if (!plain) return;
    VkMemoryRequirements m{};
    vkGetBufferMemoryRequirements(a.device, *a.pBuffer, &m);
    hostTypes(a.device, m);
    out = {m.size, m.alignment, m.memoryTypeBits, RequirementResult::Buffer};
}
static void after(Wire& w, ACreateImage& a, int64_t result) {
    if (!result && a.pImage && *a.pImage) passes::image(a.device, *a.pImage, *a.pCreateInfo);
    auto& out = exchangeAt(w.shared).requirements;
    out.kind = RequirementResult::None;
    if (result || !a.pImage || !*a.pImage || !a.pCreateInfo || a.pCreateInfo->flags || a.pCreateInfo->pNext) return;
    VkMemoryRequirements m{};
    vkGetImageMemoryRequirements(a.device, *a.pImage, &m);
    out = {m.size, m.alignment, m.memoryTypeBits, RequirementResult::Image};
}
static void after(Wire&, AGetDeviceBufferMemoryRequirements& a, int64_t) {
    hostTypes(a.device, a.pMemoryRequirements->memoryRequirements);
}
static void after(Wire&, AGetBufferMemoryRequirements& a, int64_t) {
    hostTypes(a.device, *a.pMemoryRequirements);
}
static void after(Wire&, AGetBufferMemoryRequirements2& a, int64_t) {
    hostTypes(a.device, a.pMemoryRequirements->memoryRequirements);
}

static void before(Wire& w, AAllocateMemory& a) {
    auto cfg = configOf(w.device);
    auto* c = const_cast<VkMemoryAllocateInfo*>(a.pAllocateInfo);
    auto& v = w.created;
    v = Allocation{};
    v.size = c->allocationSize;
    v.allocBytes = c->allocationSize;
    v.atomSize = cfg.atomSize;
    v.type = c->memoryTypeIndex;
    v.device = w.device;
    v.isDirect = cfg.directMode != DirectMode::None &&
                 (v.type == cfg.directCached || v.type == cfg.directCoherent);
    v.isDirectCoherent = cfg.directMode != DirectMode::None && v.type == cfg.directCoherent;
    v.isNativeCoherent = v.type < cfg.nativeCount && ((cfg.coherentMask >> v.type) & 1u) != 0;
    v.backingCoherent = cfg.cachedIsCoherent;
    if (cfg.directMode == DirectMode::Lent) { v.isLent = v.isDirect; v.backingCoherent = (v.isDirectCoherent ? cfg.shared.direct : cfg.shared.cached).coherent; return; }
    if (!v.isDirect) return;

    v.pages = std::make_unique<Pages>();
    if (cfg.directMode == DirectMode::HostPtr) {
        if (!v.size || v.size > (2ull << 30) || !v.pages->makeMemfd((v.size + 4095) & ~4095ull)) {
            w.ok = false; return;
        }
        auto f = (PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(
            w.device, "vkGetMemoryHostPointerPropertiesEXT");
        VkMemoryHostPointerPropertiesEXT props{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
        if (!f || f(w.device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, v.pages->cpu, &props) ||
            !(props.memoryTypeBits & (1u << cfg.nativeCached))) {
            w.ok = false; return;
        }
        w.importedHost = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, c->pNext,
                          VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, v.pages->cpu};
        v.allocBytes = v.pages->size;
        c->allocationSize = v.pages->size;
        c->memoryTypeIndex = cfg.nativeCached;
        c->pNext = &w.importedHost;
    } else if (cfg.directMode == DirectMode::DmaBuf) {
        if (!v.size || v.size > (2ull << 30) || !v.pages->makeDmaBuf(v.size)) {
            w.ok = false; return;
        }
        int dupFd = fcntl(v.pages->fd, F_DUPFD_CLOEXEC, 3);
        if (dupFd < 0) { w.ok = false; return; }
        auto f = (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(w.device, "vkGetMemoryFdPropertiesKHR");
        VkMemoryFdPropertiesKHR props{VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
        if (!f || f(w.device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, dupFd, &props) ||
            !(props.memoryTypeBits & (1u << cfg.nativeCached))) {
            close(dupFd); w.ok = false; return;
        }
        w.pendingImportFd = dupFd;
        w.importedFd = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, c->pNext,
                        VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, dupFd};
        v.allocBytes = v.pages->size;
        c->allocationSize = v.pages->size;
        c->memoryTypeIndex = cfg.nativeCached;
        c->pNext = &w.importedFd;
    }
}
static void after(Wire& w, AAllocateMemory& a, int64_t r) {
    if (!r) {
        w.pendingImportFd = -1; // consumed by Vulkan on VK_SUCCESS
        std::lock_guard guard(memoryLock);
        allocations[*a.pMemory] = std::move(w.created);
    } else {
        if (w.pendingImportFd >= 0) { close(w.pendingImportFd); w.pendingImportFd = -1; }
        w.created = Allocation{};
    }
}
static void after(Wire&, AFreeMemory& a, int64_t) {
    std::lock_guard guard(memoryLock);
    allocations.erase(a.memory);
}
#include "lent_calls.h"
static void before(Wire& w, AUnmapMemory& a) { w.unmap(a.memory); }
static void before(Wire& w, AUnmapMemory2& a) { w.unmap(a.pMemoryUnmapInfo->memory); }
static void before(Wire& w, AFlushMappedMemoryRanges& a) { w.ranges(true, a.memoryRangeCount, a.pMemoryRanges); }
static void after(Wire& w, AInvalidateMappedMemoryRanges& a, int64_t r) {
    if (!r) w.ranges(false, a.memoryRangeCount, a.pMemoryRanges);
}
static void before(Wire& w, AQueueSubmit& a) {
    ++w.submits;
    for (unsigned i = 0; i < a.submitCount; i++)
        if (a.pSubmits && a.pSubmits[i].commandBufferCount) { w.sync(true); break; }
}
static void before(Wire& w, AQueueSubmit2& a) {
    ++w.submits;
    for (unsigned i = 0; i < a.submitCount; i++)
        if (a.pSubmits && a.pSubmits[i].commandBufferInfoCount) { w.sync(true); break; }
}
static void after(Wire& w, AGetFenceStatus&, int64_t r) { if (!r) w.sync(false); }
static void after(Wire& w, AWaitForFences&, int64_t r) { if (!r) w.sync(false); }
static void after(Wire& w, AWaitSemaphores&, int64_t r) { if (!r) w.sync(false); }
static void after(Wire& w, ADeviceWaitIdle&, int64_t r) { if (!r) w.sync(false); }
static void after(Wire& w, AQueueWaitIdle&, int64_t r) { if (!r) w.sync(false); }
static void before(Wire& w, AAllocateCommandBuffers& a) { w.parent = (uint64_t)a.pAllocateInfo->commandPool; }
static void before(Wire& w, AAllocateDescriptorSets& a) { w.parent = (uint64_t)a.pAllocateInfo->descriptorPool; }
static void after(Wire& w, ADestroyCommandPool& a, int64_t) {
    dropChildren(K_CommandBuffer, (uint64_t)a.commandPool, w.device, w.instance);
}
static void after(Wire& w, ADestroyDescriptorPool& a, int64_t) {
    dropChildren(K_DescriptorSet, (uint64_t)a.descriptorPool, w.device, w.instance);
}
static void after(Wire& w, AResetDescriptorPool& a, int64_t r) {
    if (!r) dropChildren(K_DescriptorSet, (uint64_t)a.descriptorPool, w.device, w.instance);
}
#include "host.inc"

static bool run(Wire& w, int socket) {
    Packet p{};
    auto& exchange = exchangeAt(w.shared);
    if (!exchange.request.receive(socket, p, w.request)) return false;
    if (!p.bytes || p.bytes > capacity || p.bytes % 8) return false;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    memcpy(w.base, w.shared, p.bytes);
    w.pos = 0; w.taken = 0; w.transfer = 0; w.absolute = false;
    int64_t result = failed;
    while (w.pos < p.bytes && w.ok) {
        w.limit = p.bytes;
        size_t start = w.pos;
        auto* c = (Command*)w.take(sizeof(Command));
        if (!c || !c->op || c->op >= OP_Count || c->bytes < sizeof(Command) || c->bytes % 8 || c->bytes > p.bytes - start) {
            w.ok = false; break;
        }
        w.limit = start + c->bytes; w.begin(c->op);
        result = execute(w, c->op);
        if (w.pos != w.limit) w.ok = false;
        if (result < 0) break;
    }
    if (!w.ok || w.taken != w.request.count) {
        WARN("rejected %s at %zu/%zu fds %u/%u", opNames[w.op], w.pos, w.limit, w.taken, w.request.count);
        result = failed; w.ok = false;
    }
    w.request.release();
    __atomic_thread_fence(__ATOMIC_RELEASE);
    bool sent = exchange.response.send(socket, {protocol, w.absolute ? 1u : 0u, result, w.transfer}, w.reply);
    w.reply.release();
    ++w.packets;
    return sent && w.ok;
}
struct Channel { int socket; int region; };
static std::atomic<unsigned> workers;
static void* serve(void* arg) {
    std::unique_ptr<Channel> c((Channel*)arg);
    setpriority(PRIO_PROCESS, 0, -8);
    Wire w;
    w.shared = (uint8_t*)mmap(nullptr, wireBytes, PROT_READ | PROT_WRITE, MAP_SHARED, c->region, 0);
    close(c->region);
    w.base = (uint8_t*)mmap(nullptr, capacity, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (w.shared != MAP_FAILED && w.base != MAP_FAILED) while (run(w, c->socket)) {}
    w.request.release(); w.reply.release();
    if (w.shared != MAP_FAILED) munmap(w.shared, wireBytes);
    if (w.base != MAP_FAILED) munmap(w.base, capacity);
    close(c->socket);
    --workers;
    return nullptr;
}
int main(int argc, char** argv) {
    if (argc < 3 || strcmp(argv[1], "--fd") || strcmp(argv[2], "3")) return 2;
    for (int i = 3; i < argc; i++) { // spawn.cc says which file is what
        struct stat st{};
        if (!strcmp(argv[i], "--cache") && !fstat(4, &st) && S_ISDIR(st.st_mode) && st.st_uid == getuid()) {
            fcntl(4, F_SETFD, FD_CLOEXEC);
            cache.dir = 4;
        } else if (!strcmp(argv[i], "--buffers") && !fstat(5, &st) && S_ISSOCK(st.st_mode)) {
            fcntl(5, F_SETFD, FD_CLOEXEC);
            lent::door.socket = 5;
        } else if (!strcmp(argv[i], "--log") && !fstat(6, &st) && S_ISREG(st.st_mode)) {
            fcntl(6, F_SETFD, FD_CLOEXEC);
            logFile = 6;
        }
    }
    lent::start();
    prctl(PR_SET_NAME, "AndroidVk", 0, 0, 0);
    constexpr int ctrl = 3;
    fcntl(ctrl, F_SETFD, FD_CLOEXEC);
    {
        struct ucred peer{};
        socklen_t size = sizeof peer;
        char name[128]{}, file[40];
        if (!getsockopt(ctrl, SOL_SOCKET, SO_PEERCRED, &peer, &size)) {
            snprintf(file, sizeof file, "/proc/%d/cmdline", peer.pid);
            const int fd = open(file, O_RDONLY | O_CLOEXEC);
            if (fd >= 0) { if (read(fd, name, sizeof name - 1) < 0) name[0] = 0; close(fd); }
            LOG("draws for %s (%d)", name[0] ? name : "?", peer.pid);
        }
    }
    if (!sendPacket(ctrl, {protocol, 0, 0, cache.dir >= 0 ? 1ull : 0ull}, {})) return 3;
    Packet p{};
    Files files;
    while (receivePacket(ctrl, p, files)) {
        if (files.count != 2 || p.bytes != capacity || workers >= 128) break;
        int fd = files.fds[1];
        struct stat st{};
        int seals = fcntl(fd, F_GET_SEALS);
        if (seals < 0 || !(seals & F_SEAL_SHRINK) || !(seals & F_SEAL_GROW) ||
            fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size != wireBytes) break;
        auto* c = new Channel{files.fds[0], fd};
        ++workers;
        pthread_t t;
        if (pthread_create(&t, nullptr, serve, c)) { delete c; --workers; break; }
        files.count = 0; pthread_detach(t);
    }
    files.release();
    _exit(0);
}
