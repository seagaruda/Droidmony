// Static arm64 probe: msh ROOT /probe probe, with files mnt/sandbox/chipset/system/local and system/marker in ROOT.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void) {
    struct stat a, b;
    if (stat("/system/marker", &a) || chdir("/mnt/sandbox/chipset")) return 1;
    int fd = open("system/marker", O_RDONLY);
    if (fd < 0 || fstat(fd, &b) || a.st_ino != b.st_ino) return 2;
    close(fd);
    if (access("system/marker", R_OK) || stat("system/marker", &b) || a.st_ino != b.st_ino) return 3;
    if (access("system/local", R_OK) || open("system/../system/marker", O_RDONLY) >= 0) return 4;
    if (open("system/marker", O_WRONLY) >= 0) return 5;
    int dir = open(".", O_RDONLY | O_DIRECTORY);
    if (dir < 0 || openat(dir, "system/marker", O_RDONLY) >= 0) return 6;
    close(dir);
    if (chdir("/mnt") || open("system/marker", O_RDONLY) >= 0) return 7;
    return 0;
}
