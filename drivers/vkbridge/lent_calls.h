// The calls about HarmonyOS' buffers, and about memory a program maps, where the driver gets Android's buffers for them (lent.h). A part of host.cc.
#pragma once

// An image for a buffer. The driver learns only from the buffer how it lies in memory, so the image is made anew if the buffer turns out to be another than thought.
struct LentImage {
    VkDevice device;
    VkImageCreateInfo as;  // what was asked for, nothing hangs on it
    VkDeviceSize size = 0; // of its memory; 0: it has none yet
    VkDeviceSize row = 0;
};
static std::mutex lentLock;
static std::unordered_map<VkImage, LentImage> lentImages;
static bool lentImage(VkImage i, LentImage& to) {
    std::lock_guard guard(lentLock);
    auto it = lentImages.find(i);
    if (it == lentImages.end()) return false;
    to = it->second;
    return true;
}
static void lentGone(VkDevice d) {
    std::lock_guard guard(lentLock);
    for (auto it = lentImages.begin(); it != lentImages.end();) if (it->second.device == d) it = lentImages.erase(it); else ++it;
}
static uint32_t texel(VkFormat f) {
    if (f >= VK_FORMAT_R8_UNORM && f <= VK_FORMAT_R8_SRGB) return 1;
    if ((f >= VK_FORMAT_R4G4B4A4_UNORM_PACK16 && f <= VK_FORMAT_A1R5G5B5_UNORM_PACK16) || (f >= VK_FORMAT_R8G8_UNORM && f <= VK_FORMAT_R8G8_SRGB)) return 2;
    if (f >= VK_FORMAT_R8G8B8_UNORM && f <= VK_FORMAT_B8G8R8_SRGB) return 3;
    if (f >= VK_FORMAT_R16G16B16A16_UNORM && f <= VK_FORMAT_R16G16B16A16_SFLOAT) return 8;
    if (f >= VK_FORMAT_R8G8B8A8_UNORM && f <= VK_FORMAT_A2B10G10R10_SINT_PACK32) return 4;
    return 0;
}
static VkFormat vulkans(uint32_t android) {
    switch (android) {
    case AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM: case AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case AHARDWAREBUFFER_FORMAT_R8G8B8_UNORM: return VK_FORMAT_R8G8B8_UNORM;
    case AHARDWAREBUFFER_FORMAT_R5G6B5_UNORM: return VK_FORMAT_R5G6B5_UNORM_PACK16;
    case AHARDWAREBUFFER_FORMAT_R16G16B16A16_FLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    }
    return VK_FORMAT_UNDEFINED;
}

// ---- images ----
static void before(Wire& w, ACreateImage& a) {
    auto* c = const_cast<VkImageCreateInfo*>(a.pCreateInfo);
    auto* e = lent::find<VkExternalMemoryImageCreateInfo>(c->pNext, VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO);
    if (!e || !(e->handleTypes & lent::dmaBuf) || !configOf(a.device).lent) return;
    lent::take<void>(c, VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT);
    lent::take<void>(c, VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT);
    e->handleTypes = lent::androids;
    c->tiling = VK_IMAGE_TILING_OPTIMAL;
    c->initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    w.wantsLent = true;
}
static bool instead(Wire& w, ACreateImage& a, int64_t& r) {
    if (!w.wantsLent) return false;
    // An image can be used as its buffer can. What few programs need is left out if the driver says no
    constexpr VkImageUsageFlags without[] = {0, VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT};
    VkImageCreateInfo c = *a.pCreateInfo;
    for (auto less : without) {
        if (less && !(a.pCreateInfo->usage & less)) continue;
        c.usage = a.pCreateInfo->usage & ~less;
        r = vkCreateImage(a.device, &c, nullptr, a.pImage);
        if (!r) break;
        static std::atomic<unsigned> said;
        if (said++ < 20) WARN("image %ux%u format %d use %x flags %x for a buffer: %lld", c.extent.width, c.extent.height, c.format, c.usage, c.flags, (long long)r);
    }
    if (r) return true;
    c.pNext = nullptr;
    c.pQueueFamilyIndices = nullptr; c.queueFamilyIndexCount = 0; c.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    std::lock_guard guard(lentLock);
    lentImages[*a.pImage] = {a.device, c};
    return true;
}
static void before(Wire&, ADestroyImage& a) {
    std::lock_guard guard(lentLock);
    lentImages.erase(a.image);
}
// The program goes on using its number for the image that takes the place of another one
static void lentSwap(VkImage from, VkImage to) {
    LentImage l{};
    {
        std::lock_guard guard(lentLock);
        auto it = lentImages.find(from);
        if (it != lentImages.end()) { l = it->second; lentImages.erase(it); }
        lentImages[to] = l;
    }
    {
        std::lock_guard guard(objectLock);
        objects.edit([&](const Object& o) { return o.kind == K_Image && o.value == (uint64_t)from && o.device == l.device; }, [&](Object& o) { o.value = (uint64_t)to; });
    }
    vkDestroyImage(l.device, from, nullptr);
}
// A driver may not be asked about an image for a buffer before it has one
static bool lentNeeds(VkImage image, VkMemoryRequirements& m) {
    LentImage l{};
    if (!lentImage(image, l)) return false;
    const auto count = configOf(l.device).nativeCount;
    m.size = l.size ? l.size : VkDeviceSize(l.as.extent.width) * l.as.extent.height * std::max(1u, texel(l.as.format));
    m.alignment = 4096;
    m.memoryTypeBits = count >= 32 ? ~0u : (1u << count) - 1;
    return true;
}
static bool instead(Wire&, AGetImageMemoryRequirements& a, int64_t&) { return lentNeeds(a.image, *a.pMemoryRequirements); }
static bool instead(Wire&, AGetImageMemoryRequirements2& a, int64_t&) {
    if (!lentNeeds(a.pInfo->image, a.pMemoryRequirements->memoryRequirements)) return false;
    if (auto* d = lent::find<VkMemoryDedicatedRequirements>(a.pMemoryRequirements->pNext, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS)) d->prefersDedicatedAllocation = d->requiresDedicatedAllocation = VK_TRUE;
    return true;
}
static bool instead(Wire&, AGetImageSubresourceLayout& a, int64_t&) {
    LentImage l{};
    if (!lentImage(a.image, l)) return false;
    const VkDeviceSize row = l.row ? l.row : VkDeviceSize(l.as.extent.width) * texel(l.as.format);
    *a.pLayout = {0, l.size ? l.size : row * l.as.extent.height, row, 0, 0};
    return true;
}
static bool instead(Wire&, AGetPhysicalDeviceImageFormatProperties2& a, int64_t& r) {
    auto* in = const_cast<VkPhysicalDeviceImageFormatInfo2*>(a.pImageFormatInfo);
    auto* e = lent::find<VkPhysicalDeviceExternalImageFormatInfo>(in->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO);
    if (!e || e->handleType != lent::dmaBuf || !probePhysical(a.physicalDevice).lent) return false;
    lent::take<void>(in, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO);
    lent::take<void>(in, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT);
    in->tiling = VK_IMAGE_TILING_OPTIMAL;
    r = vkGetPhysicalDeviceImageFormatProperties2(a.physicalDevice, in, a.pImageFormatProperties);
    if (auto* x = lent::find<VkExternalImageFormatProperties>(a.pImageFormatProperties->pNext, VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES); x && !r)
        x->externalMemoryProperties = {VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT, 0, lent::dmaBuf};
    return true;
}
static bool instead(Wire&, AGetPhysicalDeviceExternalBufferProperties& a, int64_t&) {
    if (a.pExternalBufferInfo->handleType != lent::dmaBuf || !probePhysical(a.physicalDevice).lent) return false;
    a.pExternalBufferProperties->externalMemoryProperties = {VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT, 0, lent::dmaBuf};
    return true;
}

// ---- buffers of the app's ----
static bool instead(Wire&, AGetMemoryFdPropertiesKHR& a, int64_t& r) {
    auto cfg = configOf(a.device);
    if (!cfg.lent) return false;
    a.pMemoryFdProperties->memoryTypeBits = 0;
    r = VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (auto* b = lent::door.get(a.fd, false)) {
        VkAndroidHardwareBufferPropertiesANDROID p{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
        if (cfg.describe && !cfg.describe(a.device, b, &p) && p.memoryTypeBits) { a.pMemoryFdProperties->memoryTypeBits = p.memoryTypeBits; r = VK_SUCCESS; }
        AHardwareBuffer_release(b);
    }
    return true;
}
// Makes `image` one for this buffer. Its own format has to be the buffer's: blue first (HarmonyOS' 19 and 20) lies in a buffer with red first, and is then another look at the same image
static VkResult lentFit(VkImage& image, VkFormat own) {
    LentImage l{};
    if (!lentImage(image, l)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (own == VK_FORMAT_UNDEFINED || own == l.as.format || !texel(own) || texel(own) != texel(l.as.format)) return VK_SUCCESS;
    const VkFormat both[] = {own, l.as.format};
    VkImageFormatListCreateInfo looks{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, nullptr, 2, both};
    VkExternalMemoryImageCreateInfo e{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &looks, lent::androids};
    VkImageCreateInfo c = l.as;
    c.pNext = &e; c.format = own; c.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    VkImage other{};
    VkResult r = vkCreateImage(l.device, &c, nullptr, &other);
    if (r) { e.pNext = nullptr; r = vkCreateImage(l.device, &c, nullptr, &other); }
    if (r) return r;
    lentSwap(image, other);
    image = other;
    return VK_SUCCESS;
}
// A buffer of plain bytes (what Android has no format for, video): an image over it lies as the driver lays out a linear one. Whether HarmonyOS lays it out like that is only seen in the log
static VkResult lentLinear(VkImage& image, VkDeviceSize bytes, uint32_t& types) {
    LentImage l{};
    if (!lentImage(image, l)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkImageCreateInfo c = l.as;
    c.tiling = VK_IMAGE_TILING_LINEAR;
    VkImage other{};
    VkResult r = vkCreateImage(l.device, &c, nullptr, &other);
    if (r) return r;
    VkMemoryRequirements need{};
    vkGetImageMemoryRequirements(l.device, other, &need);
    const bool two = c.format == VK_FORMAT_G8_B8R8_2PLANE_420_UNORM || c.format == VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16;
    VkSubresourceLayout at[2]{};
    for (int i = 0; i <= int(two); i++) {
        VkImageSubresource s{VkImageAspectFlags(!two ? VK_IMAGE_ASPECT_COLOR_BIT : i ? VK_IMAGE_ASPECT_PLANE_1_BIT : VK_IMAGE_ASPECT_PLANE_0_BIT), 0, 0};
        vkGetImageSubresourceLayout(l.device, other, &s, &at[i]);
    }
    static std::atomic<unsigned> said;
    if (said++ < 20) LOG("linear image %ux%u format %d: rows of %llu and %llu, second plane at %llu, %llu bytes of %llu", c.extent.width, c.extent.height, c.format, (unsigned long long)at[0].rowPitch,
                         (unsigned long long)at[1].rowPitch, (unsigned long long)at[1].offset, (unsigned long long)need.size, (unsigned long long)bytes);
    if (need.size > bytes) { vkDestroyImage(l.device, other, nullptr); return VK_ERROR_INVALID_EXTERNAL_HANDLE; }
    types &= need.memoryTypeBits;
    {
        std::lock_guard guard(lentLock);
        lentImages[image].row = at[0].rowPitch;
    }
    lentSwap(image, other);
    image = other;
    return VK_SUCCESS;
}
static VkResult lentImport(AAllocateMemory& a, const MemConfig& cfg, int fd) {
    auto* c = const_cast<VkMemoryAllocateInfo*>(a.pAllocateInfo);
    std::unique_ptr<AHardwareBuffer, void (*)(AHardwareBuffer*)> b(lent::door.get(fd, true), AHardwareBuffer_release);
    if (!b || !cfg.describe) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    AHardwareBuffer_Desc d{};
    AHardwareBuffer_describe(b.get(), &d);
    VkAndroidHardwareBufferFormatPropertiesANDROID f{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    VkAndroidHardwareBufferPropertiesANDROID p{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, &f};
    const char* step = "described";
    VkResult r = cfg.describe(a.device, b.get(), &p);
    auto* only = lent::find<VkMemoryDedicatedAllocateInfo>(c->pNext, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
    VkImage image = only ? only->image : VK_NULL_HANDLE;
    uint32_t types = p.memoryTypeBits;
    const auto end = lseek(fd, 0, SEEK_END);
    const VkDeviceSize bytes = end > 0 ? VkDeviceSize(end) : p.allocationSize;
    if (!r) {
        step = "given an image";
        if (d.format == AHARDWAREBUFFER_FORMAT_BLOB) {
            if (image) r = lentLinear(image, p.allocationSize, types);
            lent::take<void>(c, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
        } else {
            r = image ? lentFit(image, f.format ? f.format : vulkans(d.format)) : VK_ERROR_INVALID_EXTERNAL_HANDLE;
            if (only) only->image = image;
        }
    }
    if (!r && !types) r = VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (!r) {
        step = "imported";
        VkImportAndroidHardwareBufferInfoANDROID in{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, c->pNext, b.get()};
        VkMemoryAllocateInfo m = *c;
        m.pNext = &in;
        m.allocationSize = p.allocationSize;
        if (m.memoryTypeIndex >= 32 || !(types >> m.memoryTypeIndex & 1)) m.memoryTypeIndex = __builtin_ctz(types);
        r = vkAllocateMemory(a.device, &m, nullptr, a.pMemory);
    }
    LentImage l{};
    if (image && !r) {
        std::lock_guard guard(lentLock);
        auto& known = lentImages[image];
        known.size = bytes;
        if (d.format != AHARDWAREBUFFER_FORMAT_BLOB) known.row = VkDeviceSize(d.stride) * std::max(1u, texel(known.as.format));
        l = known;
    }
    static std::atomic<unsigned> good, bad;
    if (r ? bad++ < 40 : good++ < 16)
        sayIt(r ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "buffer %ux%u, Android's format %u, rows of %u, use %llx: %s%s (%d); driver's format %d or %llu, types %x, %llu bytes, file %llu; image %ux%u format %d use %x",
              d.width, d.height, d.format, d.stride, (unsigned long long)d.usage, r ? "NOT " : "", step, r, f.format, (unsigned long long)f.externalFormat, p.memoryTypeBits, (unsigned long long)p.allocationSize,
              (unsigned long long)bytes, l.as.extent.width, l.as.extent.height, l.as.format, l.as.usage);
    return r;
}
static bool instead(Wire& w, AAllocateMemory& a, int64_t& r) {
    auto cfg = configOf(a.device);
    if (!cfg.lent) return false;
    auto* c = const_cast<VkMemoryAllocateInfo*>(a.pAllocateInfo);
    lent::take<void>(c, VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO); // there is no dma-buf to be had from the driver
    if (auto* in = lent::take<VkImportMemoryFdInfoKHR>(c, VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR)) {
        r = lentImport(a, cfg, in->fd);
        if (!r) close(in->fd); // it would now be Vulkan's
        return true;
    }
    auto& v = w.created;
    if (!v.isLent) return false;
    v.pages = std::make_unique<Pages>();
    r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    const auto& kind = v.isDirectCoherent ? cfg.shared.direct : cfg.shared.cached;
    VkAndroidHardwareBufferPropertiesANDROID p{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    if (v.pages->makeShared((v.size + 4095) & ~4095ull, kind.use) && !(r = cfg.describe(a.device, v.pages->buffer, &p))) {
        lent::take<void>(c, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
        VkImportAndroidHardwareBufferInfoANDROID in{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, c->pNext, v.pages->buffer};
        VkMemoryAllocateInfo m{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &in, p.allocationSize, cfg.shared.type};
        r = vkAllocateMemory(a.device, &m, nullptr, a.pMemory);
        v.allocBytes = p.allocationSize;
    }
    if (r) { static std::atomic<unsigned> said; if (said++ < 20) WARN("%llu bytes to be used together: %lld", (unsigned long long)v.size, (long long)r); }
    return true;
}

// ---- memory a program maps ----
static bool lentMemory(VkDeviceMemory m) {
    std::lock_guard guard(memoryLock);
    auto it = allocations.find(m);
    return it != allocations.end() && it->second.isLent;
}
static bool instead(Wire&, AUnmapMemory& a, int64_t&) { return lentMemory(a.memory); }
static bool instead(Wire&, AUnmapMemory2& a, int64_t&) { return lentMemory(a.pMemoryUnmapInfo->memory); }
static bool lentRanges(bool upload, VkDevice d, uint32_t n, const VkMappedMemoryRange* p, int64_t& r) {
    std::vector<VkMappedMemoryRange> rest;
    {
        std::lock_guard guard(memoryLock);
        for (uint32_t i = 0; i < n; i++) {
            auto it = allocations.find(p[i].memory);
            if (it == allocations.end() || !it->second.isLent) rest.push_back(p[i]);
            else if (!it->second.backingCoherent) lent::help(it->second.pages->fd, !upload);
        }
    }
    if (rest.size() == n) return false;
    r = rest.empty() ? VK_SUCCESS : (upload ? vkFlushMappedMemoryRanges : vkInvalidateMappedMemoryRanges)(d, uint32_t(rest.size()), rest.data());
    return true;
}
static bool instead(Wire&, AFlushMappedMemoryRanges& a, int64_t& r) { return lentRanges(true, a.device, a.memoryRangeCount, a.pMemoryRanges, r); }
static bool instead(Wire&, AInvalidateMappedMemoryRanges& a, int64_t& r) { return lentRanges(false, a.device, a.memoryRangeCount, a.pMemoryRanges, r); }

// ---- shaders ----
// HUAWEI's compiler for Android turns a shader down that names one of the capabilities ...ArrayDynamicIndexing (28 to 31), although it can do what they stand for (found out by iDroid, github.com/tiann/iDroid, on a MatePad Pro)
static void before(Wire&, ACreateShaderModule& a) {
    if (configOf(a.device).vendorID != huawei) return;
    auto* c = const_cast<VkShaderModuleCreateInfo*>(a.pCreateInfo);
    auto* code = const_cast<uint32_t*>(c->pCode);
    const size_t words = c->codeSize / 4;
    size_t to = 5, at = 5;
    for (; at + 1 < words && code[at] == (2u << 16 | 17); at += 2) if (code[at + 1] < 28 || code[at + 1] > 31) { code[to++] = code[at]; code[to++] = code[at + 1]; }
    if (to == at) return;
    memmove(code + to, code + at, (words - at) * 4);
    c->codeSize = (to + words - at) * 4;
}
