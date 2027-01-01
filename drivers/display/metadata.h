// Colour space, HDR and other metadata are shared through BufferHandle's
// reserved descriptors. Never put a lock in a graphics allocation: Android
// may map a DMA-BUF as non-cacheable memory, unsuitable for CPU atomics.
// A buffer of Android's own has no room behind its picture either, which is
// where meta.h keeps the same table.
#pragma once
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <time.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "lock.h"

namespace msh_buffer {
struct Metadata {
    uint32_t owner;
    struct Entry { uint32_t key, len; uint8_t data[504]; };
    Entry e[15];
};

constexpr int tag = 0x4d534831;  // MSH1
constexpr int seals = F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL;

inline int allocate_metadata() {
    int fd = (int)syscall(SYS_memfd_create, "msh-metadata", 3u); // MFD_CLOEXEC | MFD_ALLOW_SEALING
    if (fd < 0) return -1;
    if (ftruncate(fd, sizeof(Metadata)) || fcntl(fd, F_ADD_SEALS, seals) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

// The tables used last stay mapped, in every process a few. Such a mapping
// keeps 8 KiB, not the picture, and while it is there no other file can have
// the same number.
struct Kept { Metadata* at; uint64_t dev, ino, used; uint32_t pins; };
inline Kept kept[16];
inline uint64_t uses;
inline Lock guard;

class Mapping {
    bool once = false; // not among the kept ones: all of those were in use

    static bool acquire(Metadata* data) {
        const auto self = static_cast<uint32_t>(getpid());
        const timespec pause{0, 1000000L};
        for (unsigned attempt = 0; attempt < 168; ++attempt) {
            uint32_t owner = 0;
            if (__atomic_compare_exchange_n(&data->owner, &owner, self, false,
                                            __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                return true;
            if (attempt < 64) { sched_yield(); continue; }
            if (owner != self && (attempt % 16) == 0) {
                char path[40];
                snprintf(path, sizeof(path), "/proc/%u", owner);
                if (access(path, F_OK) < 0 && errno == ENOENT &&
                    __atomic_compare_exchange_n(&data->owner, &owner, self, false,
                                                __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                    return true;
            }
            nanosleep(&pause, nullptr);
        }
        return false;
    }

    Metadata* pin(int fd, const struct stat& st) {
        guard.lock();
        uses++;
        Kept* room = nullptr;
        for (auto& k : kept) {
            if (k.at && k.ino == (uint64_t)st.st_ino && k.dev == (uint64_t)st.st_dev) {
                k.used = uses;
                k.pins++;
                guard.unlock();
                return k.at;
            }
            if (!k.pins && (!room || k.used < room->used)) room = &k;
        }
        const int flags = fcntl(fd, F_GET_SEALS);
        void* p = flags < 0 || (flags & seals) != seals ? MAP_FAILED
            : mmap(nullptr, sizeof(Metadata), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        auto* data = p == MAP_FAILED ? nullptr : static_cast<Metadata*>(p);
        once = data && !room;
        if (data && room) {
            if (room->at) munmap(room->at, sizeof(Metadata));
            *room = {data, (uint64_t)st.st_dev, (uint64_t)st.st_ino, uses, 1};
        }
        guard.unlock();
        return data;
    }

    void unpin(Metadata* data) {
        if (once) { munmap(data, sizeof(Metadata)); return; }
        guard.lock();
        for (auto& k : kept)
            if (k.at == data) { k.pins--; break; }
        guard.unlock();
    }

public:
    Metadata* m = nullptr;
    Mapping(const Mapping&) = delete;
    Mapping& operator=(const Mapping&) = delete;

    // The file with a buffer's table, -1: it has none
    template<class Handle> static int file(const Handle& h, struct stat& st) {
        if (h.reserveFds != 1 || h.reserveInts != 1 || h.reserve[1] != tag ||
            h.reserve[0] < 0 || h.reserve[0] == h.fd) return -1;
        return fstat(h.reserve[0], &st) || !S_ISREG(st.st_mode) ||
            st.st_size != sizeof(Metadata) ? -1 : h.reserve[0];
    }

    template<class Handle> explicit Mapping(const Handle& h) {
        struct stat st{};
        const int fd = file(h, st);
        Metadata* data = fd < 0 ? nullptr : pin(fd, st);
        if (!data) return;
        if (acquire(data)) m = data;
        else unpin(data);
    }

    ~Mapping() {
        if (!m) return;
        __atomic_store_n(&m->owner, 0u, __ATOMIC_RELEASE);
        unpin(m);
    }
};

// The buffer is given back
template<class Handle> void forget(const Handle& h) {
    struct stat st{};
    if (Mapping::file(h, st) < 0) return;
    guard.lock();
    for (auto& k : kept)
        if (k.at && !k.pins && k.ino == (uint64_t)st.st_ino && k.dev == (uint64_t)st.st_dev) {
            munmap(k.at, sizeof(Metadata));
            k = {};
        }
    guard.unlock();
}
} // namespace msh_buffer
