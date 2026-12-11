#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

namespace zygisk {

struct Api;
struct AppSpecializeArgs;
struct ServerSpecializeArgs;

class ModuleBase {
public:
    virtual ~ModuleBase() = default;
    virtual void onLoad(Api *api, void *env) {}
    virtual void preAppSpecialize(AppSpecializeArgs *args) {}
    virtual void postAppSpecialize(const AppSpecializeArgs *args) {}
    virtual void preServerSpecialize(ServerSpecializeArgs *args) {}
    virtual void postServerSpecialize(const ServerSpecializeArgs *args) {}
};

struct AppSpecializeArgs {
    uid_t &uid;
    gid_t &gid;
    void *&gids;
    int &runtime_flags;
    void *&rlimit;
    int &mount_external;
    void *&se_info;
    const char *&nice_name;
    const char *&instruction_set;
    const char *&app_data_dir;
    void *const &is_child_zygote;
    void *const &is_top_app;
    void *const &pkg_data_info_list;
    void *const &whitelisted_data_info_list;
    bool *const &mount_data_dirs;
    bool *const &mount_storage_dirs;
    bool *const &mount_obb_dirs;
    bool *const &auto_close_fd;
};

struct ServerSpecializeArgs {
    uid_t &uid;
    gid_t &gid;
    void *&gids;
    int &runtime_flags;
    void *&rlimit;
    bool *const &mount_external;
};

struct Api {
    void *impl;
    enum StateFlag : uint32_t {
        PROCESS_GRANTED_ROOT = (1u << 0),
        PROCESS_ON_DENYLIST = (1u << 1),
    };
    uint32_t (*getFlags)(void *impl);
    int (*connectCompanion)(void *impl);
    int (*getModuleDir)(void *impl);
};

} // namespace zygisk

extern "C" {
void zygisk_module_entry(zygisk::Api *api, void *env);
}

