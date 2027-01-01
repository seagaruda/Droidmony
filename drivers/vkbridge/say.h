// What the bridge says on Android's side: to Android's log (tag AndroidVk) and to the container's run/gpu.log, as some phones keep an app's lines out of the first.
#pragma once
#include <android/log.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int logFile = -1;
__attribute__((format(printf, 2, 3))) static void sayIt(int level, const char* format, ...) {
    char line[700];
    timespec t{};
    clock_gettime(CLOCK_REALTIME, &t);
    int head = snprintf(line, 48, "%lld.%03ld vk %d %s", (long long)t.tv_sec, t.tv_nsec / 1000000, getpid(), level >= ANDROID_LOG_WARN ? "! " : "");
    va_list a;
    va_start(a, format);
    int n = vsnprintf(line + head, sizeof line - head - 1, format, a);
    va_end(a);
    if (n < 0) return;
    n = head + n < int(sizeof line) - 2 ? head + n : int(sizeof line) - 2;
    __android_log_print(level, "AndroidVk", "%s", line + head);
    line[n] = '\n';
    if (logFile >= 0) (void)!write(logFile, line, n + 1);
}
#define LOG(...) sayIt(ANDROID_LOG_INFO, __VA_ARGS__)
#define WARN(...) sayIt(ANDROID_LOG_WARN, __VA_ARGS__)
