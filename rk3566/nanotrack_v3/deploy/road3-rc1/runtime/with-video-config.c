// Derived from the 2026-11-19 A8 launcher. This helper is never setuid.
// Only the package's own app can be started, only by explicit --start.
// The parent namespace, SDK configuration and stock executable stay intact.
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#define ROOT "/app/road3-rc1"
#define APP ROOT "/bin/viewlink_app"
#define CFG "/param_data/systemconf.ini"
#define LOG ROOT "/log"
#define MODEL "/app/model"

static int exact_path(const char *path, int directory, struct stat *st) {
    char *resolved = realpath(path, NULL);
    const int ok = resolved && !strcmp(resolved, path) && !lstat(path, st) &&
                   (directory ? S_ISDIR(st->st_mode) : S_ISREG(st->st_mode));
    free(resolved);
    return ok;
}

static int distinct(const char *src, const char *dest, int directory) {
    struct stat a, b;
    return exact_path(src, directory, &a) && exact_path(dest, directory, &b) &&
           (a.st_dev != b.st_dev || a.st_ino != b.st_ino) && a.st_uid == geteuid() &&
           !(a.st_mode & 0077) && (directory || a.st_nlink == 1);
}

int main(int argc, char **argv) {
    if (argc != 3 || (strcmp(argv[1], "--check") && strcmp(argv[1], "--start"))) {
        fputs("usage: with-video-config --check|--start RUN_ID\n", stderr);
        return 2;
    }
    const size_t n = strlen(argv[2]);
    if (!n || n > 48 || strspn(argv[2], "0123456789-") != n) return 2;
    char log[128], config[160];
    snprintf(log, sizeof log, ROOT "/runs/%s", argv[2]);
    snprintf(config, sizeof config, ROOT "/private/%s.ini", argv[2]);
    struct stat st;
    if (getuid() != geteuid() || geteuid() != 0 ||
        !distinct(log, LOG, 1) || !distinct(config, CFG, 0) ||
        !exact_path(APP, 0, &st) || access(APP, X_OK) ||
        !exact_path(MODEL, 1, &st)) {
        fputs("unexpected private paths, app or user\n", stderr);
        return 2;
    }
    if (unshare(CLONE_NEWNS) ||
        mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) ||
        mount(config, CFG, NULL, MS_BIND, NULL) ||
        mount(log, LOG, NULL, MS_BIND, NULL) ||
        mount(MODEL, MODEL, NULL, MS_BIND, NULL) ||
        mount(NULL, MODEL, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY, NULL)) {
        perror("cannot isolate video config, log or legacy host models");
        return 1;
    }
    fprintf(stderr, "RC1_PRIVATE config=%s log=%s legacy_models=readonly\n", config, log);
    if (!strcmp(argv[1], "--check")) return 0;
    if (chdir("/app") == 0) execl(APP, APP, (char *)NULL);
    perror("RC1 app not started");
    return 1;
}
