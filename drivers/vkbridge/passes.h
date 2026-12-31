// VK_KHR_dynamic_rendering out of render passes, for a driver that has only these: that of HUAWEI's Maleoon (Vulkan 1.2). Mesa's zink, OpenGL for HarmonyOS' web engine, draws in no other way. A part of host.cc.
// There is a render pass for every way of using pictures, kept until the device goes, and a framebuffer for every set of views, kept until one of them goes. All layouts stay as they are, so that nothing waits that did not wait before.
#pragma once

namespace passes {
struct Image {
    VkDevice device;
    VkSampleCountFlagBits samples;
    uint32_t width, height; // 0: not told, a view of it can have another size
};
struct View {
    VkDevice device;
    VkFormat format;
    VkSampleCountFlagBits samples;
    uint32_t width, height;
    std::vector<VkFramebuffer> in;
};
struct Frame {
    std::string key;
    VkDevice device;
    std::vector<VkImageView> views;
};
static std::mutex lock;
static std::unordered_map<VkImage, Image> images;
static std::unordered_map<VkImageView, View> views;
static std::unordered_map<std::string, VkFramebuffer> known;
static std::unordered_map<VkFramebuffer, Frame> frames;
static std::unordered_map<std::string, std::pair<VkDevice, VkRenderPass>> made;

static bool wanted(VkDevice d) { return configOf(d).passes; }
// Compressed ones, and those of several planes
static bool blocks(VkFormat f) { return (f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK) || (f >= VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK && f <= VK_FORMAT_ASTC_12x12_SFLOAT_BLOCK) || (f >= VK_FORMAT_G8B8G8R8_422_UNORM && f <= VK_FORMAT_G16_B16_R16_3PLANE_444_UNORM); }
static bool hasStencil(VkFormat f) { return f >= VK_FORMAT_S8_UINT && f <= VK_FORMAT_D32_SFLOAT_S8_UINT; }
static bool hasDepth(VkFormat f) { return f >= VK_FORMAT_D16_UNORM && f <= VK_FORMAT_D32_SFLOAT_S8_UINT && f != VK_FORMAT_S8_UINT; }

// ---- render passes ----
struct Slot { // a picture as a render pass sees it; without a format there is none
    VkFormat format;
    VkSampleCountFlagBits samples;
    VkAttachmentLoadOp load, stencilLoad;
    VkAttachmentStoreOp store, stencilStore;
    VkImageLayout layout, stencilLayout; // the second only where the first speaks of depth alone
};
constexpr uint32_t most = 8;
struct Key { // no gaps between the fields: compared byte by byte
    uint32_t viewMask, colors;
    VkResolveModeFlagBits depthMode, stencilMode;
    Slot color[most], resolve[most], depth, depthResolve;
};
static VkRenderPass pass(VkDevice d, const Key& k) { // with the lock held
    std::string id((const char*)&d, sizeof d);
    id.append((const char*)&k, sizeof k);
    auto it = made.find(id);
    if (it != made.end()) return it->second.second;

    constexpr uint32_t all = 2 * most + 2;
    VkAttachmentDescription2 at[all];
    VkAttachmentDescriptionStencilLayout own[all];
    VkAttachmentReference2 refs[all];
    VkAttachmentReferenceStencilLayout ownRef[all];
    uint32_t n = 0, r = 0;
    auto add = [&](const Slot& s, VkImageAspectFlags aspect) {
        auto& ref = refs[r];
        ref = {VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED, 0};
        if (s.format) {
            at[n] = {VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, nullptr, 0, s.format, s.samples, s.load, s.store, s.stencilLoad, s.stencilStore, s.layout, s.layout};
            ref.attachment = n; ref.layout = s.layout; ref.aspectMask = aspect;
            if (s.stencilLayout) {
                own[n] = {VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_STENCIL_LAYOUT, nullptr, s.stencilLayout, s.stencilLayout};
                at[n].pNext = &own[n];
                ownRef[r] = {VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_STENCIL_LAYOUT, nullptr, s.stencilLayout};
                ref.pNext = &ownRef[r];
            }
            n++;
        }
        r++;
        return &ref;
    };
    // First what a pipeline knows of, too: its render pass gives these the same numbers
    for (uint32_t i = 0; i < k.colors; i++) add(k.color[i], VK_IMAGE_ASPECT_COLOR_BIT);
    auto both = [](VkFormat f) { return VkImageAspectFlags((hasDepth(f) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (hasStencil(f) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)); };
    auto* depth = k.depth.format ? add(k.depth, both(k.depth.format)) : nullptr;
    const uint32_t firstResolve = r;
    bool resolves = false;
    for (uint32_t i = 0; i < k.colors; i++) resolves |= k.resolve[i].format != 0;
    if (resolves) for (uint32_t i = 0; i < k.colors; i++) add(k.resolve[i], VK_IMAGE_ASPECT_COLOR_BIT);
    VkSubpassDescriptionDepthStencilResolve ds{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE, nullptr, k.depthMode, k.stencilMode, nullptr};
    if (k.depthResolve.format) ds.pDepthStencilResolveAttachment = add(k.depthResolve, both(k.depthResolve.format));

    VkSubpassDescription2 s{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2, k.depthResolve.format ? &ds : nullptr, 0, VK_PIPELINE_BIND_POINT_GRAPHICS, k.viewMask};
    s.colorAttachmentCount = k.colors;
    s.pColorAttachments = refs;
    s.pResolveAttachments = resolves ? refs + firstResolve : nullptr;
    s.pDepthStencilAttachment = depth;
    VkRenderPassCreateInfo2 c{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
    c.attachmentCount = n; c.pAttachments = at;
    c.subpassCount = 1; c.pSubpasses = &s;
    auto f = (PFN_vkCreateRenderPass2)vkGetDeviceProcAddr(d, "vkCreateRenderPass2");
    if (!f) f = (PFN_vkCreateRenderPass2)vkGetDeviceProcAddr(d, "vkCreateRenderPass2KHR");
    VkRenderPass p{};
    VkResult e = f ? f(d, &c, nullptr, &p) : VK_ERROR_EXTENSION_NOT_PRESENT;
    static std::atomic<unsigned> said;
    if (e ? said++ < 20 : made.size() % 64 == 63)
        sayIt(e ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "render pass %zu for dynamic rendering: %d colours, first format %d with %d samples, depth %d: %d", made.size() + 1, int(k.colors), k.color[0].format, k.color[0].samples, k.depth.format, e);
    if (e) return VK_NULL_HANDLE;
    made[id] = {d, p};
    return p;
}
// The render pass of a pipeline or of a second command buffer. It needs only the same formats and samples as the one that is drawn in
static VkRenderPass like(VkDevice d, uint32_t viewMask, uint32_t colors, const VkFormat* formats, VkFormat depth, VkFormat stencil, VkSampleCountFlagBits samples) {
    if (colors > most) return VK_NULL_HANDLE;
    auto slot = [&](VkFormat f, VkImageLayout l) {
        return f ? Slot{f, samples, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_STORE, l, VK_IMAGE_LAYOUT_UNDEFINED} : Slot{};
    };
    Key k{};
    k.viewMask = viewMask; k.colors = colors;
    for (uint32_t i = 0; i < colors; i++) k.color[i] = slot(formats ? formats[i] : VK_FORMAT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    k.depth = slot(depth ? depth : stencil, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    std::lock_guard guard(lock);
    return pass(d, k);
}

// ---- drawing ----
static VkAttachmentLoadOp loading(const VkRenderingAttachmentInfo& a, bool resumed) { return resumed || a.loadOp > VK_ATTACHMENT_LOAD_OP_DONT_CARE ? VK_ATTACHMENT_LOAD_OP_LOAD : a.loadOp; }
static VkAttachmentStoreOp storing(const VkRenderingAttachmentInfo& a, bool goesOn) { return goesOn || a.storeOp > VK_ATTACHMENT_STORE_OP_DONT_CARE ? VK_ATTACHMENT_STORE_OP_STORE : a.storeOp; }
// Depth and stencil lie in one picture, but come with a layout each, or only one of them comes
static void layouts(Slot& s, VkImageLayout depth, VkImageLayout stencil) {
    const bool alone = depth == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL || depth == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
    const bool other = stencil == VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL || stencil == VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL;
    if (!hasDepth(s.format)) { s.layout = stencil ? stencil : depth; return; }
    if (depth && !alone) { s.layout = depth; return; }
    if (!depth && stencil && !other) { s.layout = stencil; return; }
    s.layout = depth ? depth : stencil == VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    if (hasStencil(s.format)) s.stencilLayout = other ? stencil : s.layout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL ? VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL;
}
static bool begin(VkDevice d, VkCommandBuffer cb, const VkRenderingInfo& i) {
    if (i.colorAttachmentCount > most) return false;
    const bool resumed = i.flags & VK_RENDERING_RESUMING_BIT, goesOn = i.flags & VK_RENDERING_SUSPENDING_BIT;
    Key k{};
    k.viewMask = i.viewMask; k.colors = i.colorAttachmentCount;
    VkImageView used[2 * most + 2], late[most + 1];
    VkClearValue clear[2 * most + 2]{};
    uint32_t n = 0, more = 0;
    uint32_t width = UINT32_MAX, height = UINT32_MAX;
    bool ok = true, sized = true;
    std::lock_guard guard(lock);
    auto look = [&](VkImageView v) -> const View* {
        auto it = views.find(v);
        if (it == views.end()) { ok = false; return nullptr; }
        if (!it->second.width) sized = false;
        width = std::min(width, it->second.width); height = std::min(height, it->second.height);
        return &it->second;
    };
    for (uint32_t j = 0; j < k.colors; j++) {
        auto& a = i.pColorAttachments[j];
        if (!a.imageView) continue;
        auto* v = look(a.imageView);
        if (!v) break;
        k.color[j] = {v->format, v->samples, loading(a, resumed), VK_ATTACHMENT_LOAD_OP_DONT_CARE, storing(a, goesOn), VK_ATTACHMENT_STORE_OP_DONT_CARE, a.imageLayout, VK_IMAGE_LAYOUT_UNDEFINED};
        clear[n] = a.clearValue;
        used[n++] = a.imageView;
        if (!a.resolveMode || !a.resolveImageView || goesOn) continue;
        auto* to = look(a.resolveImageView);
        if (!to) break;
        k.resolve[j] = {to->format, to->samples, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_DONT_CARE, a.resolveImageLayout, VK_IMAGE_LAYOUT_UNDEFINED};
        late[more++] = a.resolveImageView;
    }
    auto* depth = i.pDepthAttachment && i.pDepthAttachment->imageView ? i.pDepthAttachment : nullptr;
    auto* stencil = i.pStencilAttachment && i.pStencilAttachment->imageView ? i.pStencilAttachment : nullptr;
    if (auto* any = depth ? depth : stencil; any && ok) if (auto* v = look(any->imageView)) {
        auto& s = k.depth;
        s.format = v->format; s.samples = v->samples;
        // what is not drawn into stays as it is
        s.load = depth ? loading(*depth, resumed) : VK_ATTACHMENT_LOAD_OP_LOAD;
        s.store = depth ? storing(*depth, goesOn) : VK_ATTACHMENT_STORE_OP_STORE;
        s.stencilLoad = stencil ? loading(*stencil, resumed) : VK_ATTACHMENT_LOAD_OP_LOAD;
        s.stencilStore = stencil ? storing(*stencil, goesOn) : VK_ATTACHMENT_STORE_OP_STORE;
        layouts(s, depth ? depth->imageLayout : VK_IMAGE_LAYOUT_UNDEFINED, stencil ? stencil->imageLayout : VK_IMAGE_LAYOUT_UNDEFINED);
        if (depth) clear[n].depthStencil.depth = depth->clearValue.depthStencil.depth;
        if (stencil) clear[n].depthStencil.stencil = stencil->clearValue.depthStencil.stencil;
        used[n++] = any->imageView;
        const auto depthMode = depth && depth->resolveImageView ? depth->resolveMode : VK_RESOLVE_MODE_NONE, stencilMode = stencil && stencil->resolveImageView && hasStencil(s.format) ? stencil->resolveMode : VK_RESOLVE_MODE_NONE;
        if ((depthMode || stencilMode) && !goesOn) if (auto* to = look((depthMode ? depth : stencil)->resolveImageView)) {
            auto& t = k.depthResolve;
            k.depthMode = depthMode; k.stencilMode = stencilMode;
            t = {to->format, to->samples, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_STORE};
            layouts(t, depthMode ? depth->resolveImageLayout : VK_IMAGE_LAYOUT_UNDEFINED, stencilMode ? stencil->resolveImageLayout : VK_IMAGE_LAYOUT_UNDEFINED);
            late[more++] = (depthMode ? depth : stencil)->resolveImageView;
        }
    }
    if (!ok) { static std::atomic<unsigned> said; if (said++ < 20) WARN("dynamic rendering into a view nobody has made"); return false; }
    for (uint32_t j = 0; j < more; j++) used[n++] = late[j];
    auto p = pass(d, k);
    if (!p) return false;

    const uint32_t right = uint32_t(i.renderArea.offset.x) + i.renderArea.extent.width, bottom = uint32_t(i.renderArea.offset.y) + i.renderArea.extent.height;
    if (!n || !sized || width < right || height < bottom) { width = right; height = bottom; }
    VkFramebufferCreateInfo c{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, p, n, used, std::max(1u, width), std::max(1u, height), i.viewMask ? 1 : std::max(1u, i.layerCount)};
    std::string id;
    auto put = [&](const auto& v) { id.append((const char*)&v, sizeof v); };
    put(d); put(p); put(c.width); put(c.height); put(c.layers);
    id.append((const char*)used, n * sizeof *used);
    VkFramebuffer f{};
    if (auto it = known.find(id); it != known.end()) f = it->second;
    else {
        if (VkResult e = vkCreateFramebuffer(d, &c, nullptr, &f)) {
            static std::atomic<unsigned> said;
            if (said++ < 20) WARN("framebuffer %ux%u with %u pictures for dynamic rendering: %d", c.width, c.height, n, e);
            return false;
        }
        known[id] = f;
        auto& frame = frames[f];
        frame = {id, d, {}};
        for (uint32_t j = 0; j < n; j++) {
            if (std::find(frame.views.begin(), frame.views.end(), used[j]) != frame.views.end()) continue;
            frame.views.push_back(used[j]);
            views[used[j]].in.push_back(f);
        }
    }
    VkRenderPassBeginInfo b{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, p, f, i.renderArea, n, clear};
    vkCmdBeginRenderPass(cb, &b, i.flags & VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE);
    return true;
}

// ---- what there is ----
static void image(VkDevice d, VkImage i, const VkImageCreateInfo& c) {
    if (!wanted(d)) return;
    const bool plain = !blocks(c.format);
    std::lock_guard guard(lock);
    images[i] = {d, c.samples, plain ? c.extent.width : 0, plain ? c.extent.height : 0};
}
static void swap(VkImage from, VkImage to) {
    std::lock_guard guard(lock);
    auto it = images.find(from);
    if (it == images.end()) return;
    auto i = it->second;
    images.erase(it);
    images[to] = i;
}
static void gone(VkImage i) {
    std::lock_guard guard(lock);
    images.erase(i);
}
static void view(VkDevice d, VkImageView v, const VkImageViewCreateInfo& c) {
    if (!wanted(d)) return;
    std::lock_guard guard(lock);
    auto it = images.find(c.image);
    if (it == images.end()) return;
    auto& i = it->second;
    auto less = [&](uint32_t n) { return n ? std::max(1u, n >> c.subresourceRange.baseMipLevel) : 0; };
    views[v] = {d, c.format, i.samples, less(i.width), less(i.height), {}};
}
// By then nothing that is drawn needs the view any more, nor what was made of it
static void gone(VkImageView v) {
    std::lock_guard guard(lock);
    auto it = views.find(v);
    if (it == views.end()) return;
    auto in = std::move(it->second.in);
    views.erase(it);
    for (auto f : in) {
        auto frame = frames.find(f);
        if (frame == frames.end()) continue;
        for (auto other : frame->second.views) if (auto o = views.find(other); o != views.end()) {
            auto& l = o->second.in;
            l.erase(std::remove(l.begin(), l.end(), f), l.end());
        }
        vkDestroyFramebuffer(frame->second.device, f, nullptr);
        known.erase(frame->second.key);
        frames.erase(frame);
    }
}
static void gone(VkDevice d) {
    std::lock_guard guard(lock);
    auto of = [&](auto& map, auto&& device, auto&& end) { for (auto it = map.begin(); it != map.end();) if (device(it->second) == d) { end(*it); it = map.erase(it); } else ++it; };
    of(frames, [](auto& f) { return f.device; }, [&](auto& f) { vkDestroyFramebuffer(d, f.first, nullptr); known.erase(f.second.key); });
    of(made, [](auto& m) { return m.first; }, [&](auto& m) { vkDestroyRenderPass(d, m.second.second, nullptr); });
    of(views, [](auto& v) { return v.device; }, [](auto&) {});
    of(images, [](auto& i) { return i.device; }, [](auto&) {});
}
static void pipelines(VkDevice d, uint32_t n, const VkGraphicsPipelineCreateInfo* all) {
    if (!wanted(d)) return;
    for (uint32_t i = 0; i < n; i++) {
        auto* c = const_cast<VkGraphicsPipelineCreateInfo*>(all + i);
        auto* r = lent::take<VkPipelineRenderingCreateInfo>(c, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
        if (c->renderPass) continue;
        const VkPipelineRenderingCreateInfo none{};
        if (!r) r = const_cast<VkPipelineRenderingCreateInfo*>(&none);
        c->renderPass = like(d, r->viewMask, r->colorAttachmentCount, r->pColorAttachmentFormats, r->depthAttachmentFormat, r->stencilAttachmentFormat, c->pMultisampleState ? c->pMultisampleState->rasterizationSamples : VK_SAMPLE_COUNT_1_BIT);
        c->subpass = 0;
    }
}
}

static bool instead(Wire& w, ACmdBeginRendering& a, int64_t&) {
    if (!w.about().passes) return false;
    // A command cannot say no; without a render pass all drawing until its end would be wrong, so the command buffer is given up
    if (!passes::begin(w.device, a.commandBuffer, *a.pRenderingInfo)) w.ok = false;
    return true;
}
static bool instead(Wire& w, ACmdEndRendering& a, int64_t&) {
    if (!w.about().passes) return false;
    vkCmdEndRenderPass(a.commandBuffer);
    return true;
}
static void after(Wire&, ACreateImageView& a, int64_t r) { if (!r) passes::view(a.device, *a.pView, *a.pCreateInfo); }
static void before(Wire&, ADestroyImageView& a) { if (a.imageView) passes::gone(a.imageView); }
static void before(Wire& w, ABeginCommandBuffer& a) {
    auto* in = const_cast<VkCommandBufferInheritanceInfo*>(a.pBeginInfo->pInheritanceInfo);
    if (!in || !(a.pBeginInfo->flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT) || !passes::wanted(w.device)) return;
    if (auto* r = lent::take<VkCommandBufferInheritanceRenderingInfo>(in, VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO)) {
        in->renderPass = passes::like(w.device, r->viewMask, r->colorAttachmentCount, r->pColorAttachmentFormats, r->depthAttachmentFormat, r->stencilAttachmentFormat, r->rasterizationSamples ? r->rasterizationSamples : VK_SAMPLE_COUNT_1_BIT);
        in->subpass = 0;
        in->framebuffer = VK_NULL_HANDLE;
    }
}
