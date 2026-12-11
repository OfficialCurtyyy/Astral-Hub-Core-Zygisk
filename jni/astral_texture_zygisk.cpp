#include <android/log.h>
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "zygisk.hpp"

#define LOG_TAG "AstralZygisk"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace {

constexpr const char *kConfigPath = "/data/adb/astral_game_suite/config.env";
constexpr const char *kGamesPath = "/data/adb/astral_game_suite/game.txt";
constexpr const char *kRuntimeStatePath = "/data/adb/astral_game_suite/runtime_tex.state";
constexpr size_t kMaxPkgLen = 192;
constexpr size_t kMaxPresetLen = 64;
constexpr size_t kMaxLineLen = 512;

struct TextureConfig {
    char target_pkg[kMaxPkgLen];
    int tex_beta_enabled;
    char tex_preset[kMaxPresetLen];
    char tex_seven_mode[kMaxPresetLen];
    int sharp_pixels;
    int hard_distance_limit;
};

using PFN_eglSwapBuffers = unsigned int (*)(void *dpy, void *surface);
using PFN_glTexParameteri = void (*)(unsigned int target, unsigned int pname, int param);

PFN_eglSwapBuffers g_orig_eglSwapBuffers = nullptr;
PFN_glTexParameteri g_orig_glTexParameteri = nullptr;
TextureConfig g_cfg = {};
bool g_matched_target = false;

void trim_newline(char *s) {
    if (!s) return;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || isspace(static_cast<unsigned char>(s[n - 1])))) {
        s[--n] = '\0';
    }
}

void strip_quotes(char *s) {
    if (!s) return;
    size_t n = strlen(s);
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') || (s[0] == '\'' && s[n - 1] == '\''))) {
        memmove(s, s + 1, n - 2);
        s[n - 2] = '\0';
    }
}

void set_default_config(TextureConfig &cfg) {
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.tex_preset, sizeof(cfg.tex_preset), "Sharp pixels");
    snprintf(cfg.tex_seven_mode, sizeof(cfg.tex_seven_mode), "Sharp pixels");
    cfg.tex_beta_enabled = 1;
    cfg.sharp_pixels = 1;
    cfg.hard_distance_limit = 1;
}

void load_config(TextureConfig &cfg) {
    set_default_config(cfg);
    FILE *fp = fopen(kConfigPath, "r");
    if (!fp) {
        return;
    }
    char line[kMaxLineLen];
    while (fgets(line, sizeof(line), fp)) {
        trim_newline(line);
        if (line[0] == '\0' || line[0] == '#') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *key = line;
        char *val = eq + 1;
        strip_quotes(val);

        if (strcmp(key, "TARGET_PKG") == 0) {
            snprintf(cfg.target_pkg, sizeof(cfg.target_pkg), "%s", val);
        } else if (strcmp(key, "TEX_BETA_ENABLED") == 0) {
            cfg.tex_beta_enabled = (atoi(val) != 0) ? 1 : 0;
        } else if (strcmp(key, "TEX_PRESET") == 0) {
            snprintf(cfg.tex_preset, sizeof(cfg.tex_preset), "%s", val);
        } else if (strcmp(key, "TEX_SEVEN_MODE") == 0) {
            snprintf(cfg.tex_seven_mode, sizeof(cfg.tex_seven_mode), "%s", val);
        } else if (strcmp(key, "SHARP_PIXELS") == 0) {
            cfg.sharp_pixels = (atoi(val) != 0) ? 1 : 0;
        } else if (strcmp(key, "HARD_DISTANCE_LIMIT") == 0) {
            cfg.hard_distance_limit = (atoi(val) != 0) ? 1 : 0;
        }
    }
    fclose(fp);
}

bool is_in_game_txt(const char *pkg) {
    if (!pkg || pkg[0] == '\0') return false;
    FILE *fp = fopen(kGamesPath, "r");
    if (!fp) return false;
    char line[kMaxLineLen];
    bool found = false;
    while (fgets(line, sizeof(line), fp)) {
        trim_newline(line);
        if (line[0] == '\0' || line[0] == '#') continue;
        if (strcmp(line, pkg) == 0) {
            found = true;
            break;
        }
    }
    fclose(fp);
    return found;
}

bool should_inject_process(const char *nice_name, const TextureConfig &cfg) {
    if (!nice_name || nice_name[0] == '\0') return false;
    if (cfg.tex_beta_enabled == 0) return false;
    if (cfg.target_pkg[0] != '\0') {
        return strcmp(nice_name, cfg.target_pkg) == 0;
    }
    return is_in_game_txt(nice_name);
}

void write_runtime_state(const char *pkg, const TextureConfig &cfg, bool egl_ok, bool gl_ok) {
    FILE *fp = fopen(kRuntimeStatePath, "w");
    if (!fp) return;
    fprintf(fp,
            "ACTIVE_PKG=%s\n"
            "TEX_BETA_ENABLED=%d\n"
            "TEX_PRESET=%s\n"
            "TEX_SEVEN_MODE=%s\n"
            "SHARP_PIXELS=%d\n"
            "HARD_DISTANCE_LIMIT=%d\n"
            "EGL_SWAP_RESOLVED=%d\n"
            "GL_TEX_PARAM_RESOLVED=%d\n",
            pkg ? pkg : "",
            cfg.tex_beta_enabled,
            cfg.tex_preset,
            cfg.tex_seven_mode,
            cfg.sharp_pixels,
            cfg.hard_distance_limit,
            egl_ok ? 1 : 0,
            gl_ok ? 1 : 0);
    fclose(fp);
}

void resolve_renderer_symbols(const char *pkg, const TextureConfig &cfg) {
    void *sym_swap = dlsym(RTLD_DEFAULT, "eglSwapBuffers");
    void *sym_texi = dlsym(RTLD_DEFAULT, "glTexParameteri");
    g_orig_eglSwapBuffers = reinterpret_cast<PFN_eglSwapBuffers>(sym_swap);
    g_orig_glTexParameteri = reinterpret_cast<PFN_glTexParameteri>(sym_texi);

    write_runtime_state(pkg, cfg, g_orig_eglSwapBuffers != nullptr, g_orig_glTexParameteri != nullptr);
    LOGI("Target %s matched (preset=%s, mode=%s, sharp=%d, hard_dist=%d, egl=%p, glTexParami=%p)",
         pkg,
         cfg.tex_preset,
         cfg.tex_seven_mode,
         cfg.sharp_pixels,
         cfg.hard_distance_limit,
         sym_swap,
         sym_texi);
}

class AstralTextureModule : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api *api, void *env) override {
        (void)api;
        (void)env;
        load_config(g_cfg);
    }

    void preAppSpecialize(zygisk::AppSpecializeArgs *args) override {
        g_matched_target = false;
        if (!args || !args->nice_name) return;
        load_config(g_cfg);
        if (should_inject_process(args->nice_name, g_cfg)) {
            g_matched_target = true;
        }
    }

    void postAppSpecialize(const zygisk::AppSpecializeArgs *args) override {
        if (!g_matched_target || !args || !args->nice_name) return;
        resolve_renderer_symbols(args->nice_name, g_cfg);
    }
};

} // namespace

extern "C" void zygisk_module_entry(zygisk::Api *api, void *env) {
    static AstralTextureModule module_instance;
    module_instance.onLoad(api, env);
}
