// Camera2 YUV_420_888 to the NV21 image shared with the guest.
// Kept independent of the camera service so that the conversion can be
// tested on-device without obtaining an image or opening a camera.
#pragma once
#include <arm_neon.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include "disp.h"

struct Table {
    bool there;
    i64_ stamp;
    u8 y[256];
    signed char c[17][128 * 128][2];
};
struct Yuv {
    const u8 *y, *u, *v;
    int ys, cs, step, w, h;
};

// Camera2 can omit padding after a plane's last pixel. U and V may be
// separate planes or overlapping views of an interleaved allocation.
static bool camera_planes(const Yuv &s, int ny, int nu, int nv) {
    if (!s.y || !s.u || !s.v || s.w < 2 || s.h < 2 || ((s.w | s.h) & 1))
        return false;
    // Stream selection in camera.cc offers at most 4096*3072 pixels.
    if (int64_t(s.w) * s.h > 4096 * 3072)
        return false;
    if (s.ys < s.w || s.step <= 0 || s.cs <= 0)
        return false;
    const int64_t columns = int64_t(s.w / 2 - 1) * s.step + 1;
    if (columns > s.cs)
        return false;
    const int64_t y = int64_t(s.h - 1) * s.ys + s.w;
    const int64_t uv = int64_t(s.h / 2 - 1) * s.cs + columns;
    return y <= ny && uv <= nu && uv <= nv;
}

// When the process has too few threads available, convert that stripe
// locally. Only join threads the system did start.
using CameraStart = int (*)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
template <class P, size_t N>
static void camera_rows(P (&parts)[N], void *(*fn)(void *), CameraStart start = pthread_create) {
    pthread_t threads[N]{};
    bool started[N]{};
    for (size_t i = 1; i < N; i++) {
        started[i] = start(&threads[i], nullptr, fn, &parts[i]) == 0;
        if (!started[i])
            fn(&parts[i]);
    }
    fn(&parts[0]);
    for (size_t i = 1; i < N; i++)
        if (started[i])
            pthread_join(threads[i], nullptr);
}

static inline u8 b8(int v) {
    return (u8)(v < 0 ? 0 : v > 255 ? 255 : v);
}
// the look over rows [a,b) (even), into NV21
static void lay(const Table &t, const Yuv &s, u8 *oy, u8 *oc, int st, int a, int b) {
    uint8x16x4_t k[4];
    for (int i = 0; i < 4; i++)
        k[i] = vld1q_u8_x4(t.y + 64 * i);
    const uint8x16_t c64 = vdupq_n_u8(64);
    for (int y = a; y < b; y++) {
        const u8 *p = s.y + (size_t)y * s.ys;
        u8 *o = oy + (size_t)y * st;
        int x = 0;
        for (; x + 16 <= s.w; x += 16) {
            uint8x16_t v = vld1q_u8(p + x);
            uint8x16_t r = vqtbl4q_u8(k[0], v);
            v = vsubq_u8(v, c64);
            r = vqtbx4q_u8(r, k[1], v);
            v = vsubq_u8(v, c64);
            r = vqtbx4q_u8(r, k[2], v);
            v = vsubq_u8(v, c64);
            r = vqtbx4q_u8(r, k[3], v);
            vst1q_u8(o + x, r);
        }
        for (; x < s.w; x++)
            o[x] = t.y[p[x]];
    }
    for (int y = a / 2; y < b / 2; y++) {
        const u8 *p = s.y + (size_t)(2 * y) * s.ys, *q = p + s.ys, *U = s.u + (size_t)y * s.cs,
                 *V = s.v + (size_t)y * s.cs;
        u8 *o = oc + (size_t)y * st;
        for (int x = 0; x < s.w; x += 2) {
            int l = (p[x] + p[x + 1] + q[x] + q[x + 1] + 2) >> 2, u = U[x / 2 * s.step], v = V[x / 2 * s.step],
                i = l >> 4, f = l & 15, j = (v >> 1) * 128 + (u >> 1);
            const signed char *A = t.c[i][j], *B = t.c[i + 1][j];
            o[x] = b8(v + ((A[1] * (16 - f) + B[1] * f + 8) >> 4));
            o[x + 1] = b8(u + ((A[0] * (16 - f) + B[0] * f + 8) >> 4));
        }
    }
}

static void lay_all(const Table &t, const Yuv &s, u8 *y, u8 *c, int st, CameraStart start = pthread_create) {
    constexpr int N = 4;
    struct Part {
        const Table *t;
        const Yuv *s;
        u8 *y;
        u8 *c;
        int st, a, b;
    } p[N];
    for (int i = 0; i < N; i++)
        p[i] = {&t, &s, y, c, st, (s.h * i / N) & ~1, (s.h * (i + 1) / N) & ~1};
    camera_rows(
        p,
        [](void *q) -> void * {
            auto &p = *(Part *)q;
            lay(*p.t, *p.s, p.y, p.c, p.st, p.a, p.b);
            return nullptr;
        },
        start);
}

// A half turn preserves the order of V and U within each colour pair.
static void half(u8 *y, int w, int h, int st) {
    auto turn = [&](auto *a, int n, int rows, int step) {
        for (int i = 0, j = rows - 1; i <= j; i++, j--) {
            auto *p = a + (size_t)i * step, *q = a + (size_t)j * step;
            if (i == j) {
                for (int k = 0; k < n / 2; k++) {
                    auto t = p[k];
                    p[k] = p[n - 1 - k];
                    p[n - 1 - k] = t;
                }
                break;
            }
            for (int k = 0; k < n; k++) {
                auto t = p[k];
                p[k] = q[n - 1 - k];
                q[n - 1 - k] = t;
            }
        }
    };
    turn(y, w, h, st);
    turn((uint16_t *)(y + (size_t)st * h), w / 2, h / 2, st / 2);
}

static void camera_rgb(u8 *nv, u8 *rgb, int st, int width, int height, CameraStart start = pthread_create) {
    struct Row {
        u8 *nv, *o;
        int st, w, h, a, b;
    } rows[4];
    for (int i = 0; i < 4; i++)
        rows[i] = {nv, rgb, st, width, height, height * i / 4, height * (i + 1) / 4};
    camera_rows(
        rows,
        [](void *p) -> void * {
            Row &r = *(Row *)p;
            for (int y = r.a; y < r.b; y++) {
                const u8 *Y = r.nv + (size_t)y * r.st;
                const u8 *C = r.nv + (size_t)r.st * r.h + (size_t)(y / 2) * r.st;
                u8 *d = r.o + (size_t)y * r.w * 4;
                for (int x = 0; x < r.w; x++) {
                    int l = (Y[x] - 16) * 298, v = C[x & ~1] - 128, u = C[x | 1] - 128;
                    d[4 * x] = b8((l + 459 * v + 128) >> 8);
                    d[4 * x + 1] = b8((l - 55 * u - 136 * v + 128) >> 8);
                    d[4 * x + 2] = b8((l + 541 * u + 128) >> 8);
                    d[4 * x + 3] = 255;
                }
            }
            return nullptr;
        },
        start);
}
