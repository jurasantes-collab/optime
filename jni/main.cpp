#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>
#include <utility>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include "zygisk.hpp"

using zygisk::Api;
using zygisk::AppSpecializeArgs;

static constexpr const char *TARGET_PACKAGE = "com.evo.inware";
static constexpr long UPTIME_OFFSET_SEC = 86400;          // +24h em segundos
static constexpr jlong UPTIME_OFFSET_MS = 86400000L;      // +24h em milissegundos

static int (*orig_clock_gettime)(clockid_t, struct timespec *) = nullptr;
static int (*orig_sysinfo)(struct sysinfo *) = nullptr;

// Métodos JNI substitutos para android.os.SystemClock
static jlong fake_elapsedRealtime(JNIEnv *, jclass) {
    struct timespec ts{};
    syscall(SYS_clock_gettime, CLOCK_BOOTTIME, &ts);
    jlong real_ms = (static_cast<jlong>(ts.tv_sec) * 1000LL) +
                    (static_cast<jlong>(ts.tv_nsec) / 1000000LL);
    return real_ms + UPTIME_OFFSET_MS;
}

static jlong fake_uptimeMillis(JNIEnv *, jclass) {
    struct timespec ts{};
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    jlong real_ms = (static_cast<jlong>(ts.tv_sec) * 1000LL) +
                    (static_cast<jlong>(ts.tv_nsec) / 1000000LL);
    return real_ms + UPTIME_OFFSET_MS;
}

static int my_clock_gettime(clockid_t clk_id, struct timespec *tp) {
    int res = static_cast<int>(syscall(SYS_clock_gettime, clk_id, tp));
    if (res == 0 && tp != nullptr &&
        (clk_id == CLOCK_BOOTTIME || clk_id == CLOCK_MONOTONIC)) {
        tp->tv_sec += UPTIME_OFFSET_SEC;
    }
    return res;
}

static int my_sysinfo(struct sysinfo *info) {
    int res = static_cast<int>(syscall(SYS_sysinfo, info));
    if (res == 0 && info != nullptr) {
        info->uptime += UPTIME_OFFSET_SEC;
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
        if (!is_target || api == nullptr || env == nullptr) return;

        // 1. Hook JNI direto em android.os.SystemClock (cobre Java/Kotlin)
        jclass sysClockCls = env->FindClass("android/os/SystemClock");
        if (sysClockCls != nullptr) {
            static const JNINativeMethod methods[] = {
                {"elapsedRealtime", "()J", reinterpret_cast<void *>(fake_elapsedRealtime)},
                {"uptimeMillis", "()J", reinterpret_cast<void *>(fake_uptimeMillis)}
            };
            env->RegisterNatives(sysClockCls, methods, 2);
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
            }
            env->DeleteLocalRef(sysClockCls);
        }

        // 2. Hook PLT nativo seguro em libc.so e /data/app/ (cobre bibliotecas C/C++)
        FILE *fp = fopen("/proc/self/maps", "r");
        if (!fp) return;

        std::vector<std::pair<dev_t, ino_t>> seen;
        char line[512];
        bool hooked = false;

        while (fgets(line, sizeof(line), fp)) {
            if (!strstr(line, ".so")) continue;
            if (strstr(line, "uptime_spoofer") ||
                strstr(line, "libzygisk") ||
                strstr(line, "/libart.so") ||
                strstr(line, "/libandroid_runtime.so")) {
                continue;
            }

            if (!strstr(line, "/libc.so") && !strstr(line, "/data/app/")) {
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
