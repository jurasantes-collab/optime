#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include "zygisk.hpp"

using zygisk::Api;
using zygisk::AppSpecializeArgs;

static constexpr const char *TARGET_PACKAGE = "flar2.devcheck";
static constexpr long UPTIME_OFFSET_SEC = 86400; // +24h

static int (*orig_clock_gettime)(clockid_t, struct timespec *) = nullptr;
static int (*orig_sysinfo)(struct sysinfo *) = nullptr;
static int (*orig_openat)(int, const char *, int, mode_t) = nullptr;

static int my_clock_gettime(clockid_t clk_id, struct timespec *tp) {
    int res = orig_clock_gettime ? orig_clock_gettime(clk_id, tp) : clock_gettime(clk_id, tp);
    if (res == 0 && tp && (clk_id == CLOCK_BOOTTIME || clk_id == CLOCK_MONOTONIC)) {
        tp->tv_sec += UPTIME_OFFSET_SEC;
    }
    return res;
}

static int my_sysinfo(struct sysinfo *info) {
    int res = orig_sysinfo ? orig_sysinfo(info) : sysinfo(info);
    if (res == 0 && info) info->uptime += UPTIME_OFFSET_SEC;
    return res;
}

static int my_openat(int dirfd, const char *pathname, int flags, mode_t mode) {
    if (pathname && strcmp(pathname, "/proc/uptime") == 0) {
        struct timespec ts{};
        orig_clock_gettime ? orig_clock_gettime(CLOCK_BOOTTIME, &ts) : clock_gettime(CLOCK_BOOTTIME, &ts);
        double fake = (double)(ts.tv_sec + UPTIME_OFFSET_SEC) + ((double)ts.tv_nsec / 1e9);

        int fd = syscall(SYS_memfd_create, "fake_uptime", MFD_CLOEXEC);
        if (fd >= 0) {
            char buf[96];
            int len = snprintf(buf, sizeof(buf), "%.2f %.2f\n", fake, fake * 1.4);
            write(fd, buf, len);
            lseek(fd, 0, SEEK_SET);
            return fd;
        }
    }
    return orig_openat ? orig_openat(dirfd, pathname, flags, mode)
                       : syscall(SYS_openat, dirfd, pathname, flags, mode);
}

class UptimeSpoofer : public zygisk::ModuleBase {
public:
    void onLoad(Api *api, JNIEnv *env) override {
        this->api = api;
        this->env = env;
    }

    void preAppSpecialize(AppSpecializeArgs *args) override {
        is_target = false;
        if (args && args->nice_name) {
            const char *pkg = env->GetStringUTFChars(args->nice_name, nullptr);
            if (pkg) {
                is_target = (strcmp(pkg, TARGET_PACKAGE) == 0);
                env->ReleaseStringUTFChars(args->nice_name, pkg);
            }
        }
        if (!is_target) api->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }

    void postAppSpecialize(const AppSpecializeArgs *) override {
        if (!is_target) return;

        FILE *fp = fopen("/proc/self/maps", "r");
        if (!fp) return;

        char line[512];
        bool hooked = false;
        while (fgets(line, sizeof(line), fp)) {
            if (strstr(line, "uptime_spoofer") || strstr(line, "libzygisk") || !strstr(line, ".so")) continue;
            unsigned int major = 0, minor = 0;
            unsigned long inode = 0;
            if (sscanf(line, "%*x-%*x %*4s %*x %x:%x %lu", &major, &minor, &inode) == 3 && inode) {
                dev_t dev = makedev(major, minor);
                api->pltHookRegister(dev, inode, "clock_gettime", (void *)my_clock_gettime, (void **)&orig_clock_gettime);
                api->pltHookRegister(dev, inode, "sysinfo", (void *)my_sysinfo, (void **)&orig_sysinfo);
                api->pltHookRegister(dev, inode, "openat", (void *)my_openat, (void **)&orig_openat);
                hooked = true;
            }
        }
        fclose(fp);
        if (hooked) api->pltHookCommit();
    }

private:
    Api *api = nullptr;
    JNIEnv *env = nullptr;
    bool is_target = false;
};

REGISTER_ZYGISK_MODULE(UptimeSpoofer)
