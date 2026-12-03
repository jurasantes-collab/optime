#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/sysmacros.h>
#include "zygisk.hpp"

using zygisk::Api;
using zygisk::AppSpecializeArgs;

static constexpr const char *TARGET_PACKAGE = "com.liuzh.deviceinfo";
static constexpr long UPTIME_OFFSET_SEC = 86400; // +24h

static int (*orig_clock_gettime)(clockid_t, struct timespec *) = nullptr;

static int my_clock_gettime(clockid_t clk_id, struct timespec *tp) {
    int res = orig_clock_gettime ? orig_clock_gettime(clk_id, tp) : -1;
    if (res == 0 && tp != nullptr &&
        (clk_id == CLOCK_BOOTTIME || clk_id == CLOCK_MONOTONIC)) {
        tp->tv_sec += UPTIME_OFFSET_SEC;
    }
    return res;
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

        char line[512];
        bool hooked = false;

        while (fgets(line, sizeof(line), fp)) {
            if (!strstr(line, "/libc.so")) continue;

            unsigned int major = 0, minor = 0;
            unsigned long inode = 0;
            if (sscanf(line, "%*x-%*x %*4s %*x %x:%x %lu", &major, &minor, &inode) == 3 && inode != 0) {
                dev_t dev = makedev(major, minor);
                api->pltHookRegister(dev, static_cast<ino_t>(inode), "clock_gettime",
                                     reinterpret_cast<void *>(my_clock_gettime),
                                     reinterpret_cast<void **>(&orig_clock_gettime));
                hooked = true;
                break;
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
