#pragma once

#include <jni.h>

#define ZYGISK_API_VERSION 4

namespace zygisk {

struct Api;
class AppSpecializeArgs;
class ServerSpecializeArgs;

class ModuleBase {
public:
    virtual void onLoad([[maybe_unused]] Api *api, [[maybe_unused]] JNIEnv *env) {}
    virtual void preAppSpecialize([[maybe_unused]] AppSpecializeArgs *args) {}
    virtual void postAppSpecialize([[maybe_unused]] const AppSpecializeArgs *args) {}
    virtual void preServerSpecialize([[maybe_unused]] ServerSpecializeArgs *args) {}
    virtual void postServerSpecialize([[maybe_unused]] const ServerSpecializeArgs *args) {}
};

struct AppSpecializeArgs {
    jint &uid;
    jint &gid;
    jintArray &gids;
    jint &runtime_flags;
    jobjectArray &rlimits;
    jint &mount_external;
    jstring &se_info;
    jstring &nice_name;
    jstring &instruction_set;
    jstring &app_data_dir;

    jintArray *const fds_to_ignore;
    jboolean *const is_child_zygote;
    jboolean *const is_top_app;
    jobjectArray *const pkg_data_info_list;
    jobjectArray *const whitelisted_data_info_list;
    jboolean *const mount_data_dirs;
    jboolean *const mount_storage_dirs;
};

struct ServerSpecializeArgs {
    jint &uid;
    jint &gid;
    jintArray &gids;
    jint &runtime_flags;
    jlong &permitted_capabilities;
    jlong &effective_capabilities;
};

enum Option : int {
    FORCE_DENYLIST_UNMOUNT = 0,
    DLCLOSE_MODULE_LIBRARY = 1,
};

enum StateFlag : uint32_t {
    PROCESS_GRANTED_ROOT = (1u << 0),
    PROCESS_ON_DENYLIST = (1u << 1),
};

struct Api {
    struct ApiTable;

    long (*registerModule)(ApiTable *, ModuleBase *);
    void *impl;

    void hookJniNativeMethods(JNIEnv *env, const char *className, JNINativeMethod *methods, int numMethods);
    void pltHookRegister(dev_t dev, ino_t inode, const char *symbol, void *newFunc, void **oldFunc);
    bool pltHookCommit();
    int connectCompanion();
    int getModuleDir();
    void setOption(Option opt);
    uint32_t getFlags();
    bool exemptFd(int fd);

    struct ApiTable {
        void *impl;
        bool (*registerModule)(ApiTable *, ModuleBase *);
        void (*hookJniNativeMethods)(JNIEnv *, const char *, JNINativeMethod *, int);
        void (*pltHookRegister)(dev_t, ino_t, const char *, void *, void **);
        bool (*pltHookCommit)();
        int (*connectCompanion)(void *);
        int (*getModuleDir)(void *);
        void (*setOption)(void *, Option);
        uint32_t (*getFlags)(void *);
        bool (*exemptFd)(void *, int);
    };
};

namespace internal {
struct ModuleAbi {
    long api_version;
    ModuleBase *impl;
    void (*preAppSpecialize)(ModuleBase *, AppSpecializeArgs *);
    void (*postAppSpecialize)(ModuleBase *, const AppSpecializeArgs *);
    void (*preServerSpecialize)(ModuleBase *, ServerSpecializeArgs *);
    void (*postServerSpecialize)(ModuleBase *, const ServerSpecializeArgs *);
};
} // namespace internal

inline void Api::hookJniNativeMethods(JNIEnv *env, const char *className, JNINativeMethod *methods, int numMethods) {
    reinterpret_cast<ApiTable *>(this)->hookJniNativeMethods(env, className, methods, numMethods);
}
inline void Api::pltHookRegister(dev_t dev, ino_t inode, const char *symbol, void *newFunc, void **oldFunc) {
    reinterpret_cast<ApiTable *>(this)->pltHookRegister(dev, inode, symbol, newFunc, oldFunc);
}
inline bool Api::pltHookCommit() {
    return reinterpret_cast<ApiTable *>(this)->pltHookCommit();
}
inline int Api::connectCompanion() {
    return reinterpret_cast<ApiTable *>(this)->connectCompanion(reinterpret_cast<ApiTable *>(this)->impl);
}
inline int Api::getModuleDir() {
    return reinterpret_cast<ApiTable *>(this)->getModuleDir(reinterpret_cast<ApiTable *>(this)->impl);
}
inline void Api::setOption(Option opt) {
    reinterpret_cast<ApiTable *>(this)->setOption(reinterpret_cast<ApiTable *>(this)->impl, opt);
}
inline uint32_t Api::getFlags() {
    return reinterpret_cast<ApiTable *>(this)->getFlags(reinterpret_cast<ApiTable *>(this)->impl);
}
inline bool Api::exemptFd(int fd) {
    return reinterpret_cast<ApiTable *>(this)->exemptFd(reinterpret_cast<ApiTable *>(this)->impl, fd);
}

} // namespace zygisk

extern "C" [[gnu::visibility("default")]] void zygisk_module_entry(void *table, void *env) {
    static zygisk::internal::ModuleAbi abi{};
    auto *api = reinterpret_cast<zygisk::Api::ApiTable *>(table);
    extern zygisk::ModuleBase *zygisk_module_factory();
    static zygisk::ModuleBase *module = zygisk_module_factory();
    abi.api_version = ZYGISK_API_VERSION;
    abi.impl = module;
    abi.preAppSpecialize = [](zygisk::ModuleBase *m, zygisk::AppSpecializeArgs *args) { m->preAppSpecialize(args); };
    abi.postAppSpecialize = [](zygisk::ModuleBase *m, const zygisk::AppSpecializeArgs *args) { m->postAppSpecialize(args); };
    abi.preServerSpecialize = [](zygisk::ModuleBase *m, zygisk::ServerSpecializeArgs *args) { m->preServerSpecialize(args); };
    abi.postServerSpecialize = [](zygisk::ModuleBase *m, const zygisk::ServerSpecializeArgs *args) { m->postServerSpecialize(args); };
    if (api->registerModule(api, module)) {
        module->onLoad(reinterpret_cast<zygisk::Api *>(table), reinterpret_cast<JNIEnv *>(env));
    }
}

#define REGISTER_ZYGISK_MODULE(clazz) \
    zygisk::ModuleBase *zygisk_module_factory() { \
        static clazz instance; \
        return &instance; \
    }
