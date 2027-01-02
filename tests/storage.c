// Install this static arm64 probe as /system/bin/sa_main in a scratch root with a /data directory.
// msh ROOT /system/bin/sa_main sa_main /system/profile/storage_manager.json shared
// Use "normal" instead of "shared" for another service, or with /data on a different filesystem.
// Optionally pass an expected sector count as the last argument. Use distinct values in the
// scratch run/boot.size and root/.fake/proc/bootdevice/size to check which file is visible.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>

int main(int argc, char **argv)
{
    if (argc != 3 && argc != 4) return 1;
    int shared = !strcmp(argv[2], "shared");
    if (!shared && strcmp(argv[2], "normal")) return 1;

    struct statvfs root, data, system;
    if (statvfs("/", &root) || statvfs("/system", &system) || !system.f_blocks) return 2;
    printf("root %llu blocks, system %llu\n", (unsigned long long)root.f_blocks,
           (unsigned long long)system.f_blocks);
    if (root.f_bsize != system.f_bsize || root.f_files != system.f_files) return 3;
    if (shared) {
        if (statvfs("/data", &data) || data.f_blocks != system.f_blocks ||
            data.f_bsize != system.f_bsize || (system.f_bavail && !data.f_bavail)) return 4;
        if (root.f_blocks || root.f_bfree || root.f_bavail) return 5;
    } else if (root.f_blocks != system.f_blocks) {
        return 6;
    }
    if (!statvfs("/missing", &root) || errno != ENOENT) return 7;
    if (argc == 4) {
        FILE *f = fopen("/proc/bootdevice/size", "r");
        if (!f) return 8;
        char line[32];
        if (!fgets(line, sizeof line, f)) return 9;
        fclose(f);
        line[strcspn(line, "\n")] = 0;
        if (strcmp(line, argv[3])) return 10;
    }
    return 0;
}
