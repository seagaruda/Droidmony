// GPU backend selection shared by the Vulkan front end and display composer.
#pragma once
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

namespace msh_gpu {
enum class Backend { Unsupported, Turnip, PanVK, Android };

inline constexpr bool strictPresentation(Backend b) noexcept {
    return b == Backend::Android;
}

inline constexpr const char* library(Backend b) noexcept {
    switch (b) {
    case Backend::Turnip: return "/vendor/lib64/passthrough/vulkan.tu.so";
    case Backend::PanVK: return "/vendor/lib64/passthrough/vulkan.mali.so";
    case Backend::Android: return "/vendor/lib64/passthrough/vulkan.android.so";
    case Backend::Unsupported: break;
    }
    return nullptr;
}

inline Backend detect() noexcept {
    static Backend cached = []() -> Backend {
        int f = open("/vendor/etc/gpu_backend", O_RDONLY | O_CLOEXEC);
        if (f >= 0) {
            char buf[32]{};
            ssize_t n = read(f, buf, sizeof buf - 1);
            close(f);
            if (n > 0) {
                if ((strstr(buf, "android") || strstr(buf, "powervr")) && !access(library(Backend::Android), R_OK))
                    return Backend::Android;
                if (strstr(buf, "mali") && !access("/dev/mali0", R_OK | W_OK) && !access(library(Backend::PanVK), R_OK))
                    return Backend::PanVK;
                if (strstr(buf, "turnip") && !access("/dev/kgsl-3d0", R_OK | W_OK) && !access(library(Backend::Turnip), R_OK))
                    return Backend::Turnip;
            }
        }
        int k = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
        if (k >= 0) { close(k); return Backend::Turnip; }
        int m = open("/dev/mali0", O_RDWR | O_CLOEXEC);
        if (m >= 0) { close(m); if (!access(library(Backend::PanVK), R_OK)) return Backend::PanVK; }
        if (!access(library(Backend::Android), R_OK)) return Backend::Android;
        return Backend::Unsupported;
    }();
    return cached;
}
} // namespace msh_gpu
