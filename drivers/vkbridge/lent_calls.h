// The calls about HarmonyOS' buffers, and about memory a program maps, where the driver gets Android's buffers for them (lent.h). A part of host.cc.
#pragma once

// An image for a buffer. The driver learns only from the buffer how it lies in memory, so the image is made anew if the buffer turns out to be another than thought.
struct LentImage {
    VkDevice device;
    VkImageCreateInfo as;  // what was asked for, nothing hangs on it
    VkDeviceSize size = 0; // of its memory; 0: it has none yet
    VkDeviceSize row = 0;
    uint32_t planes = 0;   // how HarmonyOS lays the buffer out, if it was said
    VkSubresourceLayout at[2]{};
    bool apart = false;    // each plane is bound by itself
    VkDeviceSize start = 0; // of a picture that does not begin with the buffer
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
static uint32_t planesOf(VkFormat f) {
    switch (f) {
    case VK_FORMAT_G8_B8R8_2PLANE_420_UNORM: case VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16: case VK_FORMAT_G16_B16R16_2PLANE_420_UNORM: return 2;
    case VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM: return 3;
    default: return 1;
    }
}
// Android has no picture of this format, so that it lies in a buffer of plain bytes, row after row: video, and its planes one by one
static bool rows(VkFormat f) { return f == VK_FORMAT_R8_UNORM || f == VK_FORMAT_R8G8_UNORM || f == VK_FORMAT_R16_UNORM || f == VK_FORMAT_R16G16_UNORM || planesOf(f) > 1; }
static bool painted(VkFormat f) {
    return f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_R8G8B8_UNORM || f == VK_FORMAT_R5G6B5_UNORM_PACK16 ||
           f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT;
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
    if (!configOf(a.device).lent) return;
    auto* c = const_cast<VkImageCreateInfo*>(a.pCreateInfo);
    w.laid = {};
    if (auto* m = lent::take<VkImageDrmFormatModifierExplicitCreateInfoEXT>(c, VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT); m && m->pPlaneLayouts) {
        w.laid.planes = std::min(m->drmFormatModifierPlaneCount, 2u);
        for (uint32_t i = 0; i < w.laid.planes; i++) w.laid.at[i] = m->pPlaneLayouts[i];
    }
    lent::take<void>(c, VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT);
    if (c->tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT) c->tiling = VK_IMAGE_TILING_OPTIMAL;
    auto* e = lent::find<VkExternalMemoryImageCreateInfo>(c->pNext, VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO);
    if (!e || !(e->handleTypes & lent::dmaBuf)) return;
    e->handleTypes = lent::androids;
    c->tiling = VK_IMAGE_TILING_OPTIMAL;
    if (rows(c->format)) { c->tiling = VK_IMAGE_TILING_LINEAR; lent::take<void>(c, VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO); } // an image over bytes like any other
    c->initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    w.wantsLent = true;
}
static bool instead(Wire& w, ACreateImage& a, int64_t& r) {
    if (!w.wantsLent) return false;
    // An image can be used as its buffer can. What few programs need is left out if the driver says no
    constexpr VkImageUsageFlags few = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    constexpr VkImageUsageFlags without[] = {0, VK_IMAGE_USAGE_STORAGE_BIT, few, few | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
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
    auto& l = lentImages[*a.pImage] = {a.device, c};
    l.planes = w.laid.planes; l.at[0] = w.laid.at[0]; l.at[1] = w.laid.at[1];
    return true;
}
static void before(Wire&, ADestroyImage& a) {
    passes::gone(a.image);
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
    passes::swap(from, to);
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
    const uint32_t plane = a.pSubresource->aspectMask & (VK_IMAGE_ASPECT_PLANE_1_BIT | VK_IMAGE_ASPECT_MEMORY_PLANE_1_BIT_EXT) ? 1 : 0;
    if (plane < l.planes) { *a.pLayout = l.at[plane]; return true; }
    const VkDeviceSize row = l.row ? l.row : VkDeviceSize(l.as.extent.width) * texel(l.as.format);
    *a.pLayout = {0, l.size ? l.size : row * l.as.extent.height, row, 0, 0};
    return true;
}
static bool instead(Wire&, AGetImageDrmFormatModifierPropertiesEXT& a, int64_t& r) {
    if (!configOf(a.device).lent) return false;
    a.pProperties->drmFormatModifier = 0; // DRM_FORMAT_MOD_LINEAR
    r = VK_SUCCESS;
    return true;
}
// A driver may not be asked about a format that came after it, as zink does with those of VK_KHR_maintenance5
static bool unheard(const MemConfig& cfg, VkFormat f) {
    if (!cfg.old || f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK || (f >= VK_FORMAT_G8B8G8R8_422_UNORM && f <= VK_FORMAT_G16_B16_R16_3PLANE_444_UNORM)) return false;
    return !(cfg.hdrAstc && f >= VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK && f <= VK_FORMAT_ASTC_12x12_SFLOAT_BLOCK);
}
static bool instead(Wire&, AGetPhysicalDeviceFormatProperties& a, int64_t&) {
    if (!unheard(probePhysical(a.physicalDevice), a.format)) return false;
    *a.pFormatProperties = {};
    return true;
}
static bool instead(Wire&, AGetPhysicalDeviceImageFormatProperties& a, int64_t& r) {
    if (!unheard(probePhysical(a.physicalDevice), a.format)) return false;
    r = VK_ERROR_FORMAT_NOT_SUPPORTED;
    return true;
}
static bool instead(Wire&, AGetPhysicalDeviceFormatProperties2& a, int64_t&) {
    const auto cfg = probePhysical(a.physicalDevice);
    const bool never = unheard(cfg, a.format);
    if (!never && !cfg.lent) return false;
    auto* p = a.pFormatProperties;
    auto* one = lent::take<VkDrmFormatModifierPropertiesListEXT>(p, VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT);
    auto* two = lent::take<VkDrmFormatModifierPropertiesList2EXT>(p, VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT);
    p->formatProperties = {};
    if (!never) vkGetPhysicalDeviceFormatProperties2(a.physicalDevice, a.format, p);
    const auto can = (rows(a.format) ? p->formatProperties.linearTilingFeatures : painted(a.format) ? p->formatProperties.optimalTilingFeatures : 0) & ~VkFormatFeatureFlags(VK_FORMAT_FEATURE_DISJOINT_BIT);
    const uint32_t n = cfg.lent && can & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT ? 1 : 0;
    auto answer = [&](auto* l) {
        if (!l) return;
        if (l->pDrmFormatModifierProperties && n && l->drmFormatModifierCount) l->pDrmFormatModifierProperties[0] = {0, planesOf(a.format), can};
        l->drmFormatModifierCount = n;
    };
    answer(one); answer(two);
    return true;
}
static bool instead(Wire&, AGetPhysicalDeviceImageFormatProperties2& a, int64_t& r) {
    const auto cfg = probePhysical(a.physicalDevice);
    auto* in = const_cast<VkPhysicalDeviceImageFormatInfo2*>(a.pImageFormatInfo);
    if (unheard(cfg, in->format)) { r = VK_ERROR_FORMAT_NOT_SUPPORTED; return true; }
    if (!cfg.lent) return false;
    auto* e = lent::find<VkPhysicalDeviceExternalImageFormatInfo>(in->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO);
    const bool laid = in->tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
    if (!laid && (!e || e->handleType != lent::dmaBuf)) return false;
    if (e && e->handleType == lent::dmaBuf) lent::take<void>(in, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO);
    lent::take<void>(in, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT);
    in->tiling = rows(in->format) ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL;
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
// A buffer of plain bytes (what Android has no format for, video): an image over it lies as the driver lays out a linear one. That has to be how HarmonyOS lays it out.
// So the allocator takes the driver's rows and its place for the second plane (android_vk_lent, spawn.cc). If they differ all the same, an image as wide as the row fits, and shows a margin; planes at other places are bound one by one
static VkResult lentLinear(VkImage& image, VkDeviceSize bytes, uint32_t& types) {
    LentImage l{};
    if (!lentImage(image, l)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    const uint32_t n = std::min(planesOf(l.as.format), 2u);
    const uint32_t px = n > 1 ? l.as.format == VK_FORMAT_G8_B8R8_2PLANE_420_UNORM ? 1 : 2 : std::max(1u, texel(l.as.format));
    const VkDeviceSize row = l.planes ? l.at[0].rowPitch : 0;
    const uint32_t wide = row % px ? 0 : uint32_t(row / px);
    struct Try { uint32_t width; bool apart; } all[] = {{l.as.extent.width, false}, {l.as.extent.width, true}, {wide, false}, {wide, true}};
    VkImage best{};
    LentImage as = l;
    uint32_t bits = 0;
    bool fits = false;
    VkSubresourceLayout first[2]{};
    VkResult r = VK_ERROR_FORMAT_NOT_SUPPORTED;
    const bool each = n > 1 && l.planes > 1 && configOf(l.device).apart;
    for (auto& t : all) {
        if (!t.width || (t.apart && !each) || (&t >= all + 2 && wide == l.as.extent.width)) continue;
        VkImageCreateInfo c = l.as;
        c.tiling = VK_IMAGE_TILING_LINEAR;
        c.extent.width = t.width;
        if (t.apart) c.flags |= VK_IMAGE_CREATE_DISJOINT_BIT;
        VkImage other{};
        if (VkResult e = vkCreateImage(l.device, &c, nullptr, &other)) { if (!best) r = e; continue; }
        VkSubresourceLayout at[2]{};
        bool good = true;
        uint32_t may = ~0u;
        for (uint32_t i = 0; i < n; i++) {
            VkImageSubresource s{VkImageAspectFlags(n < 2 ? VK_IMAGE_ASPECT_COLOR_BIT : i ? VK_IMAGE_ASPECT_PLANE_1_BIT : VK_IMAGE_ASPECT_PLANE_0_BIT), 0, 0};
            vkGetImageSubresourceLayout(l.device, other, &s, &at[i]);
            if (row) good &= at[i].rowPitch == l.at[i].rowPitch && (t.apart || at[i].offset - at[0].offset == l.at[i].offset - l.at[0].offset);
        }
        if (!best && !first[0].rowPitch) { first[0] = at[0]; first[1] = at[1]; }
        const VkDeviceSize start = l.planes ? l.at[0].offset : 0;
        bool room = true;
        for (uint32_t i = 0; i < (t.apart ? n : 1); i++) {
            VkMemoryRequirements2 need{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
            VkImagePlaneMemoryRequirementsInfo one{VK_STRUCTURE_TYPE_IMAGE_PLANE_MEMORY_REQUIREMENTS_INFO, nullptr, i ? VK_IMAGE_ASPECT_PLANE_1_BIT : VK_IMAGE_ASPECT_PLANE_0_BIT};
            VkImageMemoryRequirementsInfo2 what{VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, t.apart ? &one : nullptr, other};
            vkGetImageMemoryRequirements2(l.device, &what, &need);
            auto& m = need.memoryRequirements;
            const VkDeviceSize from = t.apart ? l.at[i].offset : start;
            room &= from + m.size <= bytes && !(m.alignment && from % m.alignment);
            may &= m.memoryTypeBits;
        }
        if (!room || (best && !good)) { vkDestroyImage(l.device, other, nullptr); if (!best) r = VK_ERROR_INVALID_EXTERNAL_HANDLE; continue; }
        if (best) vkDestroyImage(l.device, best, nullptr);
        best = other; bits = may; fits = good; r = VK_SUCCESS;
        as.as = c; as.as.pNext = nullptr; as.apart = t.apart; as.start = start; as.row = at[0].rowPitch;
        if (good) break;
    }
    static std::atomic<unsigned> said, odd;
    if (r || !fits ? odd++ < 30 : said++ < 10)
        sayIt(r || !fits ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "linear image %ux%u format %d: the driver has rows of %llu and %llu, the second plane at %llu; HarmonyOS %llu, %llu, %llu; taken %u wide%s in %llu bytes%s: %d", l.as.extent.width, l.as.extent.height, l.as.format,
              (unsigned long long)first[0].rowPitch, (unsigned long long)first[1].rowPitch, (unsigned long long)first[1].offset, (unsigned long long)l.at[0].rowPitch, (unsigned long long)l.at[1].rowPitch, (unsigned long long)l.at[1].offset,
              as.as.extent.width, as.apart ? ", planes apart," : "", (unsigned long long)bytes, fits ? "" : ", which does NOT fit", r);
    if (r) return r;
    types &= bits;
    {
        std::lock_guard guard(lentLock);
        lentImages[image] = as;
    }
    lentSwap(image, best);
    image = best;
    return VK_SUCCESS;
}
static VkResult lentBind(VkDevice d, const VkBindImageMemoryInfo& b) {
    LentImage l{};
    const bool known = lentImage(b.image, l);
    VkBindImageMemoryInfo i = b;
    if (!known || !l.apart) { if (known) i.memoryOffset += l.start; return vkBindImageMemory2(d, 1, &i); }
    VkBindImagePlaneMemoryInfo which[2];
    VkBindImageMemoryInfo both[2] = {b, b};
    for (int p = 0; p < 2; p++) {
        which[p] = {VK_STRUCTURE_TYPE_BIND_IMAGE_PLANE_MEMORY_INFO, b.pNext, p ? VK_IMAGE_ASPECT_PLANE_1_BIT : VK_IMAGE_ASPECT_PLANE_0_BIT};
        both[p].pNext = &which[p];
        both[p].memoryOffset += l.at[p].offset;
    }
    return vkBindImageMemory2(d, 2, both);
}
static bool instead(Wire&, ABindImageMemory& a, int64_t& r) {
    LentImage l{};
    if (!lentImage(a.image, l) || (!l.apart && !l.start)) return false;
    r = lentBind(a.device, {VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, nullptr, a.image, a.memory, a.memoryOffset});
    return true;
}
static bool instead(Wire&, ABindImageMemory2& a, int64_t& r) {
    bool any = false;
    for (uint32_t i = 0; i < a.bindInfoCount && !any; i++) { LentImage l{}; any = lentImage(a.pBindInfos[i].image, l) && (l.apart || l.start); }
    if (!any) return false;
    r = VK_SUCCESS;
    for (uint32_t i = 0; i < a.bindInfoCount && !r; i++) r = lentBind(a.device, a.pBindInfos[i]);
    return true;
}
static VkResult lentImport(AAllocateMemory& a, const MemConfig& cfg, int fd) {
    auto* c = const_cast<VkMemoryAllocateInfo*>(a.pAllocateInfo);
    std::unique_ptr<AHardwareBuffer, void (*)(AHardwareBuffer*)> b(lent::door.get(fd, true), AHardwareBuffer_release);
    if (!b || !cfg.describe) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    AHardwareBuffer_Desc d{};
    AHardwareBuffer_describe(b.get(), &d);
    VkAndroidHardwareBufferFormatPropertiesANDROID f{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    // Plain bytes have no format. Asked for it nevertheless, the driver of a Mate 60 Pro (1.2.231) says that there is no such buffer: no video and no picture of the camera
    VkAndroidHardwareBufferPropertiesANDROID p{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, d.format == AHARDWAREBUFFER_FORMAT_BLOB ? nullptr : &f};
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
    if (v.pages->makeShared((v.size + 4095) & ~4095ull, kind.use, !kind.coherent) && !(r = cfg.describe(a.device, v.pages->buffer, &p))) {
        lent::take<void>(c, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
        do {
            VkImportAndroidHardwareBufferInfoANDROID in{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, c->pNext, v.pages->buffer};
            VkMemoryAllocateInfo m{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &in, p.allocationSize, cfg.shared.type};
            r = vkAllocateMemory(a.device, &m, nullptr, a.pMemory);
        } while (r && lent::take<void>(c, VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO)); // addresses for shaders are more than the driver may give for such memory, and few need them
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
            else if (auto& m = it->second; !m.backingCoherent && p[i].offset < m.size) lent::help(m.pages->fd, m.pages->cpu, p[i].offset, std::min(p[i].size, m.size - p[i].offset), !upload); // VK_WHOLE_SIZE is the largest number
        }
    }
    if (rest.size() == n) return false;
    r = rest.empty() ? VK_SUCCESS : (upload ? vkFlushMappedMemoryRanges : vkInvalidateMappedMemoryRanges)(d, uint32_t(rest.size()), rest.data());
    return true;
}
static bool instead(Wire&, AFlushMappedMemoryRanges& a, int64_t& r) { return lentRanges(true, a.device, a.memoryRangeCount, a.pMemoryRanges, r); }
static bool instead(Wire&, AInvalidateMappedMemoryRanges& a, int64_t& r) { return lentRanges(false, a.device, a.memoryRangeCount, a.pMemoryRanges, r); }

// ---- shaders ----
#include "corners.h"
// HUAWEI's compiler for Android turns a shader down that names one of the capabilities ...ArrayDynamicIndexing (28 to 31), although it can do what they stand for (found out by iDroid, github.com/tiann/iDroid, on a MatePad Pro)
// What a shader names is kept, to be said if no pipeline comes of it: that is where a compiler shows what it does not know
static std::mutex shaderLock;
struct Shader { std::string names; size_t print; std::vector<uint32_t> code; };
static std::unordered_map<VkShaderModule, Shader> shaders;
static size_t shadersKept; // words
static std::string names(const VkShaderModuleCreateInfo& c) {
    std::string all = std::to_string(c.codeSize) + " bytes, capabilities";
    for (size_t i = 5; i + 1 < c.codeSize / 4 && c.pCode[i] == (2u << 16 | 17); i += 2) all += " " + std::to_string(c.pCode[i + 1]);
    return all;
}
static void after(Wire&, ACreateShaderModule& a, int64_t r) {
    if (configOf(a.device).vendorID != huawei) return;
    static std::atomic<unsigned> said;
    if (r) { if (said++ < 40) WARN("shader NOT taken (%lld): %s", (long long)r, names(*a.pCreateInfo).c_str()); return; }
    std::lock_guard guard(shaderLock);
    auto& c = *a.pCreateInfo;
    const size_t n = c.codeSize / 4;
    auto& s = shaders[*a.pShaderModule];
    s.names = names(c); s.print = std::hash<std::string_view>{}({(const char*)c.pCode, c.codeSize});
    if (shadersKept + n <= 4u << 20) { s.code.assign(c.pCode, c.pCode + n); shadersKept += n; }
}
static void before(Wire&, ADestroyShaderModule& a) {
    std::lock_guard guard(shaderLock);
    if (auto it = shaders.find(a.shaderModule); it != shaders.end()) { shadersKept -= it->second.code.size(); shaders.erase(it); }
}
static void before(Wire&, ACreateShaderModule& a) {
    if (configOf(a.device).vendorID != huawei) return;
    auto* c = const_cast<VkShaderModuleCreateInfo*>(a.pCreateInfo);
    auto* code = const_cast<uint32_t*>(c->pCode);
    const size_t words = c->codeSize / 4;
    size_t to = 5, at = 5;
    for (; at + 1 < words && code[at] == (2u << 16 | 17); at += 2) if (code[at + 1] < 28 || code[at + 1] > 31) { code[to++] = code[at]; code[to++] = code[at + 1]; }
    if (to != at) {
        memmove(code + to, code + at, (words - at) * 4);
        c->codeSize = (to + words - at) * 4;
    }
    static thread_local std::vector<uint32_t> better; // has to last until the driver has read it
    better = corners::gathered(c->pCode, c->codeSize / 4);
    if (better.empty()) return;
    c->pCode = better.data(); c->codeSize = better.size() * 4;
    static std::atomic<unsigned> said;
    if (said++ < 3) sayIt(ANDROID_LOG_INFO, "the corners of a geometry or tessellation shader are gathered in a block");
}

#include "net.h"
template<class Stage> static void unmade(const char* what, int64_t r, uint32_t n, const Stage* s) {
    static std::atomic<unsigned> said;
    const unsigned number = ++said;
    if (number > 40) return;
    std::lock_guard guard(shaderLock);
    WARN("%s pipeline NOT made (%lld)", what, (long long)r);
    for (uint32_t i = 0; i < n; i++) if (auto it = shaders.find(s[i].module); it != shaders.end()) {
        WARN("  stage %x: %s", s[i].stage, it->second.names.c_str());
        if (number <= 3) net::write64(100 + number, s[i].stage, it->second.code); // what it is that the driver does not take
    }
}
// What the compiler died of: the shaders of a pipeline with their constants
static std::set<size_t> deadly; // under shaderLock
template<class Stage> static size_t printOf(uint32_t n, const Stage* s) {
    size_t all = n;
    auto add = [&](size_t v) { all = (all ^ v) * 0x100000001b3; };
    std::lock_guard guard(shaderLock);
    for (uint32_t i = 0; i < n; i++) {
        auto it = shaders.find(s[i].module);
        if (it == shaders.end()) return 0;
        add(s[i].stage); add(it->second.print);
        if (auto* c = s[i].pSpecializationInfo) {
            for (uint32_t k = 0; k < c->mapEntryCount; k++) { add(c->pMapEntries[k].constantID); add(c->pMapEntries[k].offset); }
            add(std::hash<std::string_view>{}({(const char*)c->pData, c->dataSize}));
        }
    }
    return all;
}
static bool known(size_t print) { std::lock_guard guard(shaderLock); return print && deadly.count(print); }
template<class Stage> static void died(const char* what, int sig, size_t print, uint32_t n, const Stage* s) {
    cache.leave();
    const unsigned number = net::falls;
    WARN("the phone's shader compiler ended with signal %d at a %s pipeline; it draws nothing now (%u)", sig, what, number);
    std::lock_guard guard(shaderLock);
    if (print) deadly.insert(print);
    if (number > 4) return;
    for (uint32_t i = 0; i < n; i++) if (auto it = shaders.find(s[i].module); it != shaders.end()) {
        WARN("  stage %x: %s", s[i].stage, it->second.names.c_str());
        net::write64(number, s[i].stage, it->second.code);
    }
}
// One pipeline after the other, each with what it says or, if the compiler dies of that, with the same but for the shaders
template<class Info, class Make, class Empty> static bool caught(const char* what, VkDevice d, uint32_t n, const Info* infos, VkPipeline* to, int64_t& r, Make&& make, Empty&& empty) {
    if (configOf(d).vendorID != huawei) return false;
    bool old = false;
    if (net::falls) for (uint32_t i = 0; i < n; i++) old |= known(empty.print(infos[i]));
    int sig = old ? 0 : net::over([&] { r = make(n, infos, to); });
    if (!old && !sig) return true;
    net::Clock clock; // what follows needs memory, too, whose lock the compiler may have held
    int64_t all = VK_SUCCESS;
    for (uint32_t i = 0; i < n; i++) {
        Info c = infos[i];
        c.flags &= ~VkPipelineCreateFlags(VK_PIPELINE_CREATE_DERIVATIVE_BIT); c.basePipelineHandle = VK_NULL_HANDLE; c.basePipelineIndex = -1;
        if (auto* f = lent::find<VkPipelineCreationFeedbackCreateInfo>(c.pNext, VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO)) f->pipelineStageCreationFeedbackCount = 0;
        to[i] = VK_NULL_HANDLE;
        const size_t print = empty.print(c);
        if (!known(print)) {
            if (n > 1 || old) sig = net::over([&] { r = make(1, &c, &to[i]); });
            if (!sig) { if (r && !all) all = r; continue; }
            empty.died(sig, print, c);
        }
        to[i] = VK_NULL_HANDLE;
        if (!empty.take(c) || net::over([&] { r = make(1, &c, &to[i]); }) || r) { to[i] = VK_NULL_HANDLE; all = VK_ERROR_UNKNOWN; WARN("nor is there an empty %s pipeline (%lld)", what, (long long)r); }
        empty.done();
    }
    r = all;
    return true;
}
static bool instead(Wire&, ACreateShaderModule& a, int64_t& r) {
    if (configOf(a.device).vendorID != huawei) return false;
    const int sig = net::over([&] { r = vkCreateShaderModule(a.device, a.pCreateInfo, nullptr, a.pShaderModule); });
    if (!sig) return true;
    net::Clock clock;
    const unsigned number = net::falls;
    WARN("the phone's shader compiler ended with signal %d at a shader by itself (%u): %s", sig, number, names(*a.pCreateInfo).c_str());
    if (number <= 4) net::write64(number, 0, {a.pCreateInfo->pCode, a.pCreateInfo->pCode + a.pCreateInfo->codeSize / 4});
    *a.pShaderModule = VK_NULL_HANDLE;
    r = VK_ERROR_UNKNOWN;
    return true;
}
static bool instead(Wire&, ACreateGraphicsPipelines& a, int64_t& r) {
    struct Empty {
        VkDevice d; VkPipelineShaderStageCreateInfo s[2]{}; VkPipelineInputAssemblyStateCreateInfo form{};
        size_t print(const VkGraphicsPipelineCreateInfo& c) { return printOf(c.stageCount, c.pStages); }
        void died(int sig, size_t print, const VkGraphicsPipelineCreateInfo& c) { ::died("graphics", sig, print, c.stageCount, c.pStages); }
        bool take(VkGraphicsPipelineCreateInfo& c) {
            uint32_t n = 1;
            for (uint32_t i = 0; i < c.stageCount; i++) if (c.pStages[i].stage == VK_SHADER_STAGE_FRAGMENT_BIT) n = 2;
            s[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, net::module(d, net::outside), "main"};
            s[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, n > 1 ? net::module(d, net::nothing) : VK_NULL_HANDLE, "main"};
            form = c.pInputAssemblyState ? *c.pInputAssemblyState : VkPipelineInputAssemblyStateCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            if (form.topology == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST) form.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            c.pStages = s; c.stageCount = n; c.pInputAssemblyState = &form; c.pTessellationState = nullptr;
            return s[0].module && (n == 1 || s[1].module);
        }
        void done() { for (auto& x : s) if (x.module) { vkDestroyShaderModule(d, x.module, nullptr); x.module = VK_NULL_HANDLE; } }
    };
    return caught("graphics", a.device, a.createInfoCount, a.pCreateInfos, a.pPipelines, r,
                  [&](uint32_t n, auto* c, VkPipeline* p) { return vkCreateGraphicsPipelines(a.device, net::falls ? VK_NULL_HANDLE : a.pipelineCache, n, c, nullptr, p); }, Empty{a.device});
}
static bool instead(Wire&, ACreateComputePipelines& a, int64_t& r) {
    struct Empty {
        VkDevice d; VkShaderModule m{};
        size_t print(const VkComputePipelineCreateInfo& c) { return printOf(1, &c.stage); }
        void died(int sig, size_t print, const VkComputePipelineCreateInfo& c) { ::died("compute", sig, print, 1, &c.stage); }
        bool take(VkComputePipelineCreateInfo& c) {
            m = net::module(d, net::idle);
            c.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main"};
            return m;
        }
        void done() { if (m) vkDestroyShaderModule(d, m, nullptr); m = VK_NULL_HANDLE; }
    };
    return caught("compute", a.device, a.createInfoCount, a.pCreateInfos, a.pPipelines, r,
                  [&](uint32_t n, auto* c, VkPipeline* p) { return vkCreateComputePipelines(a.device, net::falls ? VK_NULL_HANDLE : a.pipelineCache, n, c, nullptr, p); }, Empty{a.device});
}
// Afterwards the driver's caches are left alone
static bool instead(Wire&, AGetPipelineCacheData& a, int64_t& r) { if (!net::falls) return false; *a.pDataSize = 0; r = VK_SUCCESS; return true; }
static bool instead(Wire&, AMergePipelineCaches&, int64_t& r) { if (!net::falls) return false; r = VK_SUCCESS; return true; }
static bool instead(Wire&, ADestroyPipelineCache&, int64_t& r) { if (!net::falls) return false; r = 0; return true; }

// ---- commands ----
// Transform feedback's stage and accesses mean nothing to a driver without it. Where zink stands in for it, the vertex shader is what writes (drivers/mesa/mesa.patch)
static VkPipelineStageFlags stage(VkPipelineStageFlags s) { return s & VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT ? (s & ~VkPipelineStageFlags(VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT)) | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : s; }
static VkAccessFlags reach(VkAccessFlags a) {
    constexpr VkAccessFlags those = VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_READ_BIT_EXT | VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT;
    return a & those ? (a & ~those) | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT : a;
}
static void before(Wire& w, ACmdPipelineBarrier& a) {
    if (w.about().feedback) return;
    a.srcStageMask = stage(a.srcStageMask); a.dstStageMask = stage(a.dstStageMask);
    auto all = [](uint32_t n, const auto* p) { for (uint32_t i = 0; i < n; i++) { auto& b = const_cast<std::remove_const_t<std::remove_reference_t<decltype(*p)>>&>(p[i]); b.srcAccessMask = reach(b.srcAccessMask); b.dstAccessMask = reach(b.dstAccessMask); } };
    all(a.memoryBarrierCount, a.pMemoryBarriers); all(a.bufferMemoryBarrierCount, a.pBufferMemoryBarriers); all(a.imageMemoryBarrierCount, a.pImageMemoryBarriers);
}
