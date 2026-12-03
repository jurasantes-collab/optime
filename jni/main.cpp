#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cstdarg>
#include <vector>
#include <utility>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include "zygisk.hpp"

using zygisk::Api;
using zygisk::AppSpecializeArgs;

static constexpr const char *TARGET_PACKAGE = "ru.andr7e.deviceinfohw";
static constexpr long UPTIME_OFFSET_SEC = 86400; // +24h

static int (*orig_clock_gettime)(clockid_t, struct timespec *) = nullptr;
static int (*orig_sysinfo)(struct sysinfo *) = nullptr;
static int (*orig_openat)(int, const char *, int, ...) = nullptr;

static int my_clock_gettime(clockid_t clk_id, struct timespec *tp) {
    int res = orig_clock_gettime
                  ? orig_clock_gettime(clk_id, tp)
                  : static_cast<int>(syscall(SYS_clock_gettime, clk_id, tp));
    if (res == 0 && tp != nullptr &&
        (clk_id == CLOCK_BOOTTIME || clk_id == CLOCK_MONOTONIC)) {
        tp->tv_sec += UPTIME_OFFSET_SEC;
    }
    return res;
}

static int my_sysinfo(struct sysinfo *info) {
    int res = orig_sysinfo
                  ? orig_sysinfo(info)
                  : static_cast<int>(syscall(SYS_sysinfo, info));
    if (res == 0 && info != nullptr) {
        info->uptime += UPTIME_OFFSET_SEC;
    }
    return res;
}

static int my_openat(int dirfd, const char *pathname, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = static_cast<mode_t>(va_arg(ap, int));
        va_end(ap);
    }

    if (pathname != nullptr && strcmp(pathname, "/proc/uptime") == 0) {
        struct timespec ts{};
        syscall(SYS_clock_gettime, CLOCK_BOOTTIME, &ts);
        double fake = static_cast<double>(ts.tv_sec + UPTIME_OFFSET_SEC) +
                      (static_cast<double>(ts.tv_nsec) / 1e9);

        int fd = static_cast<int>(syscall(SYS_memfd_create, "fake_uptime", MFD_CLOEXEC));
        if (fd >= 0) {
            char buf[96];
            int len = snprintf(buf, sizeof(buf), "%.2f %.2f\n", fake, fake * 1.4);
            if (len > 0) {
                write(fd, buf, static_cast<size_t>(len));
            }
            lseek(fd, 0, SEEK_SET);
            return fd;
        }
    }

    if (orig_openat) {
        return (flags & O_CREAT) ? orig_openat(dirfd, pathname, flags, mode)
                               : orig_openat(dirfd, pathname, flags);
    }
    return static_cast<int>(syscall(SYS_openat, dirfd, pathname, flags, mode));
}

class UptimeSpoofer : public zygisk::ModuleBase {
public:
    void onLoad(Api *api, JNIEnv *env) override {
        this->api = api;
        this->env = env;
    }

    void preAppSpecialize(AppSpecializeArgs *args) override {
        is_target = false;
        if (args != nullptr && args->nice_name != nullptr && env != nullptr) {
            const char *pkg = env->GetStringUTFChars(args->nice_name, nullptr);
            if (pkg != nullptr) {
                is_target = (strcmp(pkg, TARGET_PACKAGE) == 0);
                env->ReleaseStringUTFChars(args->nice_name, pkg);
            }
        }
        if (!is_target && api != nullptr) {
            api->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
        }
    }

    void postAppSpecialize(const AppSpecializeArgs *) override {
        if (!is_target || api == nullptr) return;

        FILE *fp = fopen("/proc/self/maps", "r");
        if (!fp) return;

        std::vector<std::pair<dev_t, ino_t>> seen;
        char line[512];
        bool hooked = false;

        while (fgets(line, sizeof(line), fp)) {
            if (!strstr(line, ".so")) continue;
            if (strstr(line, "uptime_spoofer") ||
                strstr(line, "libzygisk") ||
                strstr(line, "/libc.so") ||
                strstr(line, "/libdl.so") ||
                strstr(line, "/libm.so") ||
                strstr(line, "/libart.so") ||
                strstr(line, "/apex/")) {
                continue;
            }

            unsigned int major = 0, minor = 0;
            unsigned long inode = 0;
            if (sscanf(line, "%*x-%*x %*4s %*x %x:%x %lu", &major, &minor, &inode) == 3 && inode != 0) {
                dev_t dev = makedev(major, minor);
                bool already = false;
                for (const auto &entry : seen) {
                    if (entry.first == dev && entry.second == static_cast<ino_t>(inode)) {
                        already = true;
                        break;
                    }
                }
                if (already) continue;
                seen.emplace_back(dev, static_cast<ino_t>(inode));

                api->pltHookRegister(dev, static_cast<ino_t>(inode), "clock_gettime",
                                     reinterpret_cast<void *>(my_clock_gettime),
                                     reinterpret_cast<void **>(&orig_clock_gettime));
                api->pltHookRegister(dev, static_cast<ino_t>(inode), "sysinfo",
                                     reinterpret_cast<void *>(my_sysinfo),
                                     reinterpret_cast<void **>(&orig_sysinfo));
                api->pltHookRegister(dev, static_cast<ino_t>(inode), "openat",
                                     reinterpret_cast<void *>(my_openat),
                                     reinterpret_cast<void **>(&orig_openat));
                hooked = true;
            }
        }
        fclose(fp);

        if (hooked) {
            api->pltHookCommit();
        }
    }

private:
    Api *api = nullptr;
    JNIEnv *env = nullptr;
    bool is_target = false;
};

REGISTER_ZYGISK_MODULE(UptimeSpoofer)
