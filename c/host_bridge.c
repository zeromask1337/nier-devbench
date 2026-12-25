#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* ---- POSIX helpers ---- */

int32_t devbench_getuid(void) {
    return (int32_t)getuid();
}

int32_t devbench_flock_open(const char *path, int32_t shared, int32_t nonblocking) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    int op = (shared ? LOCK_SH : LOCK_EX) | (nonblocking ? LOCK_NB : 0);
    if (flock(fd, op) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

int32_t devbench_close_fd(int32_t fd) {
    return close(fd);
}

int32_t devbench_link(const char *oldpath, const char *newpath) {
    return link(oldpath, newpath);
}

int32_t devbench_symlink(const char *target, const char *linkpath) {
    return symlink(target, linkpath);
}

typedef struct {
    int32_t exists;
    int32_t is_file;
    int32_t is_dir;
    int32_t is_symlink;
    uint64_t size;
    int64_t mtime_ns;
    uint64_t dev;
    uint64_t ino;
} DevbenchStat;

int32_t devbench_lstat(const char *path, DevbenchStat *out) {
    memset(out, 0, sizeof(*out));
    struct stat st;
    if (lstat(path, &st) != 0) {
        if (errno == ENOENT || errno == ENOTDIR) {
            return 0;
        }
        return -1;
    }
    out->exists = 1;
    out->is_file = S_ISREG(st.st_mode) ? 1 : 0;
    out->is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    out->is_symlink = S_ISLNK(st.st_mode) ? 1 : 0;
    out->size = (uint64_t)st.st_size;
    out->mtime_ns = (int64_t)st.st_mtim.tv_sec * 1000000000LL + (int64_t)st.st_mtim.tv_nsec;
    out->dev = (uint64_t)st.st_dev;
    out->ino = (uint64_t)st.st_ino;
    return 0;
}

int32_t devbench_realpath(const char *path, uint8_t *buf, size_t cap, size_t *out_len) {
    char *resolved = realpath(path, NULL);
    if (!resolved) return -1;
    size_t len = strlen(resolved);
    if (len > cap) {
        free(resolved);
        errno = ERANGE;
        return -1;
    }
    memcpy(buf, resolved, len);
    *out_len = len;
    free(resolved);
    return 0;
}

int32_t devbench_samefile(const char *a, const char *b) {
    struct stat sa, sb;
    if (stat(a, &sa) != 0 || stat(b, &sb) != 0) return 0;
    return (sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino) ? 1 : 0;
}

int32_t devbench_pipe(int32_t *out_fds) {
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return -1;
    /* Keep the read end FD_CLOEXEC; allow only the write end to be inherited by Gamescope (-R fd). */
    int flags = fcntl(fds[1], F_GETFD);
    if (flags < 0 || fcntl(fds[1], F_SETFD, flags & ~FD_CLOEXEC) != 0) {
        int saved = errno;
        close(fds[0]);
        close(fds[1]);
        errno = saved;
        return -1;
    }
    out_fds[0] = fds[0];
    out_fds[1] = fds[1];
    return 0;
}

int64_t devbench_poll_read(int32_t fd, int32_t timeout_ms, uint8_t *buf, size_t cap) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int rc = poll(&pfd, 1, timeout_ms);
    if (rc < 0) return -1;
    if (rc == 0) return 0;
    ssize_t n = read(fd, buf, cap);
    if (n < 0) return -1;
    return (int64_t)n;
}

int32_t devbench_chmod(const char *path, uint32_t mode) {
    return chmod(path, (mode_t)mode);
}

int32_t devbench_utime_ns(const char *path, int64_t mtime_ns) {
    struct timespec ts[2];
    ts[0].tv_sec = mtime_ns / 1000000000LL;
    ts[0].tv_nsec = mtime_ns % 1000000000LL;
    if (ts[0].tv_nsec < 0) { ts[0].tv_sec -= 1; ts[0].tv_nsec += 1000000000LL; }
    ts[1] = ts[0];
    return utimensat(AT_FDCWD, path, ts, 0);
}

int64_t devbench_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

int64_t devbench_realtime_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

void devbench_sleep_ms(uint64_t ms) {
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000ULL);
    req.tv_nsec = (long)((ms % 1000ULL) * 1000000ULL);
    nanosleep(&req, NULL);
}

/* ---- Dynamic NVML bridge (libnvidia-ml.so.1) ---- */

#define LOAD_SYM(dst, lib_handle, sym_name)            \
    do {                                               \
        void *_raw_sym = dlsym((lib_handle), (sym_name)); \
        memcpy(&(dst), &_raw_sym, sizeof(dst));        \
    } while (0)

typedef struct {
    void *lib;
    void *device;
    int (*shutdown)(void);
    int (*get_util)(void *, uint32_t *);
    int (*get_mem)(void *, uint64_t *);
    int (*get_clock)(void *, uint32_t, uint32_t *);
    int (*get_temp)(void *, uint32_t, uint32_t *);
    int (*get_power)(void *, uint32_t *);
    int (*get_pstate)(void *, uint32_t *);
    int (*get_throttle)(void *, uint64_t *);
} DevbenchNvml;

typedef struct {
    int64_t mono_ns;
    uint32_t gpu_pct;
    uint32_t mem_busy_pct;
    uint64_t vram_mib;
    uint32_t core_mhz;
    uint32_t mem_mhz;
    uint32_t temp_c;
    uint32_t power_mw;
    uint32_t pstate;
    uint64_t throttle_mask;
    int64_t probe_ns;
} DevbenchNvmlSample;

uint64_t devbench_nvml_open(uint32_t index) {
    void *lib = dlopen("libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) return 0;
    int (*init_v2)(void) = NULL;
    int (*shutdown)(void) = NULL;
    int (*get_handle)(uint32_t, void **) = NULL;
    LOAD_SYM(init_v2, lib, "nvmlInit_v2");
    LOAD_SYM(shutdown, lib, "nvmlShutdown");
    LOAD_SYM(get_handle, lib, "nvmlDeviceGetHandleByIndex_v2");
    if (!init_v2 || !shutdown || !get_handle) {
        dlclose(lib);
        return 0;
    }
    if (init_v2() != 0) {
        dlclose(lib);
        return 0;
    }
    void *device = NULL;
    if (get_handle(index, &device) != 0) {
        shutdown();
        dlclose(lib);
        return 0;
    }
    DevbenchNvml *ctx = calloc(1, sizeof(DevbenchNvml));
    if (!ctx) {
        shutdown();
        dlclose(lib);
        return 0;
    }
    ctx->lib = lib;
    ctx->device = device;
    ctx->shutdown = shutdown;
    LOAD_SYM(ctx->get_util, lib, "nvmlDeviceGetUtilizationRates");
    LOAD_SYM(ctx->get_mem, lib, "nvmlDeviceGetMemoryInfo");
    LOAD_SYM(ctx->get_clock, lib, "nvmlDeviceGetClockInfo");
    LOAD_SYM(ctx->get_temp, lib, "nvmlDeviceGetTemperature");
    LOAD_SYM(ctx->get_power, lib, "nvmlDeviceGetPowerUsage");
    LOAD_SYM(ctx->get_pstate, lib, "nvmlDeviceGetPerformanceState");
    LOAD_SYM(ctx->get_throttle, lib, "nvmlDeviceGetCurrentClocksThrottleReasons");
    if (!ctx->get_util || !ctx->get_mem || !ctx->get_clock || !ctx->get_temp ||
        !ctx->get_power || !ctx->get_pstate || !ctx->get_throttle) {
        shutdown();
        dlclose(lib);
        free(ctx);
        return 0;
    }
    return (uint64_t)(uintptr_t)ctx;
}

int32_t devbench_nvml_read(uint64_t handle, DevbenchNvmlSample *out) {
    if (!handle || !out) return -1;
    DevbenchNvml *ctx = (DevbenchNvml *)(uintptr_t)handle;
    memset(out, 0, sizeof(*out));
    uint32_t util[2] = {0, 0};
    uint64_t mem[3] = {0, 0, 0};
    int64_t start = devbench_monotonic_ns();
    if (ctx->get_util(ctx->device, util) != 0) return -1;
    if (ctx->get_mem(ctx->device, mem) != 0) return -1;
    if (ctx->get_clock(ctx->device, 0, &out->core_mhz) != 0) return -1;
    if (ctx->get_clock(ctx->device, 2, &out->mem_mhz) != 0) return -1;
    if (ctx->get_temp(ctx->device, 0, &out->temp_c) != 0) return -1;
    if (ctx->get_power(ctx->device, &out->power_mw) != 0) return -1;
    if (ctx->get_pstate(ctx->device, &out->pstate) != 0) return -1;
    if (ctx->get_throttle(ctx->device, &out->throttle_mask) != 0) return -1;
    out->mono_ns = start;
    out->gpu_pct = util[0];
    out->mem_busy_pct = util[1];
    out->vram_mib = mem[2] >> 20;
    out->probe_ns = devbench_monotonic_ns() - start;
    return 0;
}

void devbench_nvml_close(uint64_t handle) {
    if (!handle) return;
    DevbenchNvml *ctx = (DevbenchNvml *)(uintptr_t)handle;
    if (ctx->shutdown) ctx->shutdown();
    if (ctx->lib) dlclose(ctx->lib);
    free(ctx);
}

/* ---- Dynamic X11 + XTest bridge (libX11.so.6, libXtst.so.6) ---- */

static int x11_ignore_error(void *d, void *e) {
    (void)d;
    (void)e;
    return 0;
}

typedef struct {
    void *x11;
    void *xtst;
    void *display;
    unsigned long root;
    void *(*open_display)(const char *);
    int (*close_display)(void *);
    unsigned long (*default_root)(void *);
    unsigned long (*intern_atom)(void *, const char *, int);
    int (*get_prop)(void *, unsigned long, unsigned long, long, long, int, unsigned long,
                    unsigned long *, int *, unsigned long *, unsigned long *, unsigned char **);
    int (*xfree)(void *);
    int (*get_input_focus)(void *, unsigned long *, int *);
    int (*get_geometry)(void *, unsigned long, unsigned long *, int *, int *,
                        unsigned int *, unsigned int *, unsigned int *, unsigned int *);
    unsigned long (*string_to_keysym)(const char *);
    unsigned int (*keysym_to_keycode)(void *, unsigned long);
    int (*grab_server)(void *);
    int (*ungrab_server)(void *);
    int (*xsync)(void *, int);
    int (*fake_key)(void *, unsigned int, int, unsigned long);
} DevbenchX11;

int32_t devbench_x11_probe_display(const char *display_name) {
    void *x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (!x11) return 0;
    void *(*open_d)(const char *) = NULL;
    int (*close_d)(void *) = NULL;
    LOAD_SYM(open_d, x11, "XOpenDisplay");
    LOAD_SYM(close_d, x11, "XCloseDisplay");
    if (!open_d || !close_d) {
        dlclose(x11);
        return 0;
    }
    void *d = open_d(display_name);
    if (!d) {
        dlclose(x11);
        return 0;
    }
    close_d(d);
    dlclose(x11);
    return 1;
}

uint64_t devbench_x11_open(const char *display_name) {
    void *x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    void *xtst = dlopen("libXtst.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (!x11 || !xtst) {
        if (x11) dlclose(x11);
        if (xtst) dlclose(xtst);
        return 0;
    }
    void *(*set_err)(int (*)(void *, void *)) = NULL;
    LOAD_SYM(set_err, x11, "XSetErrorHandler");
    if (set_err) set_err(x11_ignore_error);
    DevbenchX11 *ctx = calloc(1, sizeof(DevbenchX11));
    if (!ctx) {
        dlclose(x11);
        dlclose(xtst);
        return 0;
    }
    ctx->x11 = x11;
    ctx->xtst = xtst;
    LOAD_SYM(ctx->open_display, x11, "XOpenDisplay");
    LOAD_SYM(ctx->close_display, x11, "XCloseDisplay");
    LOAD_SYM(ctx->default_root, x11, "XDefaultRootWindow");
    LOAD_SYM(ctx->intern_atom, x11, "XInternAtom");
    LOAD_SYM(ctx->get_prop, x11, "XGetWindowProperty");
    LOAD_SYM(ctx->xfree, x11, "XFree");
    LOAD_SYM(ctx->get_input_focus, x11, "XGetInputFocus");
    LOAD_SYM(ctx->get_geometry, x11, "XGetGeometry");
    LOAD_SYM(ctx->string_to_keysym, x11, "XStringToKeysym");
    LOAD_SYM(ctx->keysym_to_keycode, x11, "XKeysymToKeycode");
    LOAD_SYM(ctx->grab_server, x11, "XGrabServer");
    LOAD_SYM(ctx->ungrab_server, x11, "XUngrabServer");
    LOAD_SYM(ctx->xsync, x11, "XSync");
    LOAD_SYM(ctx->fake_key, xtst, "XTestFakeKeyEvent");
    if (!ctx->open_display || !ctx->close_display || !ctx->default_root || !ctx->intern_atom ||
        !ctx->get_prop || !ctx->xfree || !ctx->get_input_focus || !ctx->get_geometry ||
        !ctx->string_to_keysym || !ctx->keysym_to_keycode || !ctx->grab_server ||
        !ctx->ungrab_server || !ctx->xsync || !ctx->fake_key) {
        dlclose(x11);
        dlclose(xtst);
        free(ctx);
        return 0;
    }
    ctx->display = ctx->open_display(display_name);
    if (!ctx->display) {
        dlclose(x11);
        dlclose(xtst);
        free(ctx);
        return 0;
    }
    ctx->root = ctx->default_root(ctx->display);
    return (uint64_t)(uintptr_t)ctx;
}

void devbench_x11_close(uint64_t handle) {
    if (!handle) return;
    DevbenchX11 *ctx = (DevbenchX11 *)(uintptr_t)handle;
    if (ctx->display && ctx->close_display) ctx->close_display(ctx->display);
    if (ctx->xtst) dlclose(ctx->xtst);
    if (ctx->x11) dlclose(ctx->x11);
    free(ctx);
}

static int x11_prop_u64(DevbenchX11 *ctx, unsigned long win, const char *name, uint64_t *out) {
    unsigned long atom = ctx->intern_atom(ctx->display, name, 1);
    if (!atom) return 0;
    unsigned long typ = 0, count = 0, rest = 0;
    int bits = 0;
    unsigned char *buf = NULL;
    int st = ctx->get_prop(ctx->display, win, atom, 0, 128, 0, 0, &typ, &bits, &count, &rest, &buf);
    int ok = 0;
    if (st == 0 && buf && count > 0 && bits == 32) {
        *out = (uint64_t)(*(unsigned long *)buf);
        ok = 1;
    }
    if (buf) ctx->xfree(buf);
    return ok;
}

static int x11_has_class(DevbenchX11 *ctx, unsigned long win, const char *target) {
    unsigned long atom = ctx->intern_atom(ctx->display, "WM_CLASS", 1);
    if (!atom) return 0;
    unsigned long typ = 0, count = 0, rest = 0;
    int bits = 0;
    unsigned char *buf = NULL;
    int st = ctx->get_prop(ctx->display, win, atom, 0, 128, 0, 0, &typ, &bits, &count, &rest, &buf);
    int found = 0;
    if (st == 0 && buf && count > 0 && bits == 8) {
        size_t pos = 0;
        size_t tlen = strlen(target);
        while (pos < count) {
            size_t end = pos;
            while (end < count && buf[end] != 0) end++;
            if (end - pos == tlen && memcmp(buf + pos, target, tlen) == 0) {
                found = 1;
                break;
            }
            pos = end + 1;
        }
    }
    if (buf) ctx->xfree(buf);
    return found;
}

typedef struct {
    int32_t valid;
    uint64_t wid;
    uint64_t pid;
    uint32_t width;
    uint32_t height;
    int32_t is_nier_class;
} DevbenchX11Focus;

int32_t devbench_x11_query_focus(uint64_t handle, DevbenchX11Focus *out) {
    memset(out, 0, sizeof(*out));
    if (!handle) return -1;
    DevbenchX11 *ctx = (DevbenchX11 *)(uintptr_t)handle;
    uint64_t wid = 0;
    if (!x11_prop_u64(ctx, ctx->root, "_NET_ACTIVE_WINDOW", &wid) || !wid) return 0;
    unsigned long focus = 0;
    int revert = 0;
    ctx->get_input_focus(ctx->display, &focus, &revert);
    if ((uint64_t)focus != wid) return 0;
    uint64_t pid = 0;
    if (!x11_prop_u64(ctx, (unsigned long)wid, "_NET_WM_PID", &pid) || !pid) return 0;
    out->is_nier_class = x11_has_class(ctx, (unsigned long)wid, "steam_app_524220");
    out->wid = wid;
    out->pid = pid;
    unsigned long rwin = 0;
    int rx = 0, ry = 0;
    unsigned int rw = 0, rh = 0, rb = 0, rd = 0;
    if (ctx->get_geometry(ctx->display, (unsigned long)wid, &rwin, &rx, &ry, &rw, &rh, &rb, &rd)) {
        out->width = rw;
        out->height = rh;
        out->valid = 1;
    }
    return 0;
}

int32_t devbench_x11_grab(uint64_t handle) {
    if (!handle) return -1;
    DevbenchX11 *ctx = (DevbenchX11 *)(uintptr_t)handle;
    ctx->grab_server(ctx->display);
    return 0;
}

int32_t devbench_x11_ungrab_sync(uint64_t handle) {
    if (!handle) return -1;
    DevbenchX11 *ctx = (DevbenchX11 *)(uintptr_t)handle;
    ctx->ungrab_server(ctx->display);
    ctx->xsync(ctx->display, 0);
    return 0;
}

int32_t devbench_x11_key_event(uint64_t handle, const char *key_name, int32_t down) {
    if (!handle) return -1;
    DevbenchX11 *ctx = (DevbenchX11 *)(uintptr_t)handle;
    unsigned long sym = ctx->string_to_keysym(key_name);
    if (!sym) return -2;
    unsigned int code = ctx->keysym_to_keycode(ctx->display, sym);
    if (!code) return -2;
    int ok = ctx->fake_key(ctx->display, code, down ? 1 : 0, 0);
    return ok ? 0 : -1;
}
