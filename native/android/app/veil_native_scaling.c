#include "veil_native_scaling.h"

#include <limits.h>
#include <stdlib.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static const char setting_key[] = "VeilNativeHardwareScaling";
static const char active_key[] = "VeilNativeHardwareScalingActive";
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char settings_path[PATH_MAX];
static char resolution_path[PATH_MAX];
typedef struct {
    const char *key;
    const char *filename;
    char path[PATH_MAX];
    _Atomic int enabled;
} GraphicsSwitch;

enum { DYNAMIC_RESOLUTION, HEAT_RESPONSE, CPU_HINTS };
static GraphicsSwitch switches[] = {
    [DYNAMIC_RESOLUTION] = {.key = "VeilDynamicResolution", .filename = "veil-dynamic-resolution"},
    [HEAT_RESPONSE] = {.key = "VeilResolutionHeatResponse", .filename = "veil-resolution-heat-response"},
    [CPU_HINTS] = {.key = "VeilCpuPerformanceHints", .filename = "veil-cpu-performance-hints"},
};

static GraphicsSwitch *find_switch(const char *key)
{
    for (size_t i = 0; i < sizeof switches / sizeof switches[0]; ++i)
        if (!strcasecmp(key, switches[i].key)) return &switches[i];
    return NULL;
}

static int display_width = 1920;
static int display_height = 1080;
typedef struct { int width, height; } Resolution;
static Resolution fallback_resolutions[3] = {{1920, 1080}, {1920, 1080}, {960, 540}};
static Resolution *resolutions = fallback_resolutions;
static int resolution_count;
static int native_resolution;
static int requested_resolution;
static int active_resolution;

// A launch owns one immutable list: indices cannot change underneath an open
// options menu. Persist dimensions, not OS mode IDs or enumeration order.
static int add_resolution(int width, int height)
{
    if (width <= 0 || height <= 0) return -1;
    if (height > width) { int swap = width; width = height; height = swap; }
    for (int i = 0; i < resolution_count; ++i)
        if (resolutions[i].width == width && resolutions[i].height == height) return i;
    resolutions[resolution_count] = (Resolution){width, height};
    return resolution_count++;
}

void veil_display_resolutions(const int *sizes, int count, int width, int height)
{
    pthread_mutex_lock(&lock);
    if (!resolution_count) {
        if (!sizes || count < 0) count = 0;
        Resolution *items = calloc((size_t)count + 3, sizeof *items);
        if (items) resolutions = items;
        else count = 0;
        add_resolution(1920, 1080);
        native_resolution = add_resolution(width > 0 ? width : 1920, height > 0 ? height : 1080);
        add_resolution(960, 540);
        for (int i = 0; i < count; ++i) add_resolution(sizes[2*i], sizes[2*i+1]);
    }
    pthread_mutex_unlock(&lock);
}

static int resolution_index(int width, int height)
{
    for (int i = 0; i < resolution_count; ++i)
        if (resolutions[i].width == width && resolutions[i].height == height) return i;
    return 0;
}
static int initialized;
static char upscaler_path[PATH_MAX];
static _Atomic int upscaler_mode = OA_UPSCALE_NONE;
static int upscaler_initialized;
static char scale_3d_path[PATH_MAX];
static _Atomic int scale_3d_level = 0;
static int scale_3d_initialized;
static const int percentages[] = {0, 25, 50, 75, 100};
enum { DEFAULT_PRESET = 4, PRESET_COUNT = sizeof percentages / sizeof percentages[0] };
static int requested = DEFAULT_PRESET;
static int active = DEFAULT_PRESET;

static void load_switch(const char *root, GraphicsSwitch *setting)
{
    int size = snprintf(setting->path, PATH_MAX, "%s/%s", root, setting->filename);
    if (size < 0 || size >= PATH_MAX) {
        setting->path[0] = '\0';
        return;
    }
    FILE *file = fopen(setting->path, "r");
    if (file) {
        int option;
        char extra;
        if (fscanf(file, "%d %c", &option, &extra) == 1 && option == 1)
            atomic_store(&setting->enabled, 1);
        fclose(file);
    }
}

static void load_upscaler_locked(const char *root)
{
    if (upscaler_initialized || !root)
        return;
    int size = snprintf(upscaler_path, sizeof upscaler_path, "%s/veil-upscaler-mode", root);
    if (size < 0 || (size_t)size >= sizeof upscaler_path) {
        upscaler_path[0] = '\0';
    } else {
        FILE *file = fopen(upscaler_path, "r");
        if (file) {
            int option;
            char extra;
            if (fscanf(file, "%d %c", &option, &extra) == 1 &&
                option >= OA_UPSCALE_NONE && option <= OA_UPSCALE_SGSR2)
                atomic_store(&upscaler_mode, option);
            fclose(file);
        }
    }
    upscaler_initialized = 1;
}

static void load_3d_scale_locked(const char *root)
{
    if (scale_3d_initialized || !root)
        return;
    int size = snprintf(scale_3d_path, sizeof scale_3d_path, "%s/veil-3d-scale", root);
    if (size < 0 || (size_t)size >= sizeof scale_3d_path) {
        scale_3d_path[0] = '\0';
    } else {
        FILE *file = fopen(scale_3d_path, "r");
        if (file) {
            int option;
            char extra;
            if (fscanf(file, "%d %c", &option, &extra) == 1 &&
                option >= 0 && option <= 3)
                atomic_store(&scale_3d_level, option);
            fclose(file);
        }
    }
    scale_3d_initialized = 1;
}

int veil_native_scaling_percent(const char *root)
{
    pthread_mutex_lock(&lock);
    if (!initialized && root) {
        int size = snprintf(settings_path, sizeof settings_path, "%s/veil-native-scaling", root);
        if (size < 0 || (size_t)size >= sizeof settings_path) {
            settings_path[0] = '\0';
        } else {
            FILE *file = fopen(settings_path, "r");
            if (file) {
                int option;
                char extra;
                if (fscanf(file, "%d %c", &option, &extra) == 1) {
                    if (option == 1)
                        option = 100;
                    for (int i = 0; i < PRESET_COUNT; ++i) {
                        if (percentages[i] == option) {
                            requested = i;
                            break;
                        }
                    }
                }
                fclose(file);
            }
        }
        for (size_t i = 0; i < sizeof switches / sizeof switches[0]; ++i)
            load_switch(root, &switches[i]);
        active = requested;
        initialized = 1;
    }
    if (root) {
        load_upscaler_locked(root);
        load_3d_scale_locked(root);
    }
    int percent = percentages[active];
    pthread_mutex_unlock(&lock);
    return percent;
}

int veil_upscaler_mode(const char *root)
{
    if (!root || upscaler_initialized)
        return atomic_load_explicit(&upscaler_mode, memory_order_relaxed);
    pthread_mutex_lock(&lock);
    load_upscaler_locked(root);
    int mode = atomic_load_explicit(&upscaler_mode, memory_order_relaxed);
    pthread_mutex_unlock(&lock);
    return mode;
}

int veil_3d_scale_level(const char *root)
{
    if (!root || scale_3d_initialized)
        return atomic_load_explicit(&scale_3d_level, memory_order_relaxed);
    pthread_mutex_lock(&lock);
    load_3d_scale_locked(root);
    int level = atomic_load_explicit(&scale_3d_level, memory_order_relaxed);
    pthread_mutex_unlock(&lock);
    return level;
}

int veil_dynamic_resolution_enabled(void)
{
    return atomic_load(&switches[DYNAMIC_RESOLUTION].enabled);
}

int veil_resolution_heat_response_enabled(void)
{
    return atomic_load(&switches[HEAT_RESPONSE].enabled);
}

int veil_cpu_performance_hints_enabled(void)
{
    return atomic_load_explicit(&switches[CPU_HINTS].enabled, memory_order_relaxed);
}

int veil_render_resolution(const char *root, int window_width, int window_height,
                           int *width, int *height)
{
    veil_display_resolutions(NULL, 0, window_width, window_height);
    pthread_mutex_lock(&lock);
    display_width = window_width;
    display_height = window_height;
    if (!resolution_path[0] && root) {
        int size = snprintf(resolution_path, sizeof resolution_path, "%s/render-scale", root);
        if (size < 0 || (size_t)size >= sizeof resolution_path) {
            resolution_path[0] = '\0';
        } else {
            FILE *file = fopen(resolution_path, "r");
            if (file) {
                char mode[64], extra;
                int width, height;
                if (fscanf(file, "%63s", mode) == 1) {
                    if (!strcmp(mode, "native")) requested_resolution = native_resolution;
                    else if (!strcmp(mode, "50")) requested_resolution = resolution_index(960, 540);
                    else if (sscanf(mode, "%dx%d%c", &width, &height, &extra) == 2)
                        requested_resolution = resolution_index(width, height);
                    // Legacy "100" and unavailable sizes use the safe 1920x1080 default.
                }
                fclose(file);
            }
        }
        active_resolution = requested_resolution;
    }
    int native = active_resolution == native_resolution;
    *width = resolutions[active_resolution].width;
    *height = resolutions[active_resolution].height;
    pthread_mutex_unlock(&lock);
    return native;
}

int veil_native_scaling_read(const char *section, const char *key, char *value)
{
    if (!section || !key || strcasecmp(section, "DEFAULT"))
        return 0;
    pthread_mutex_lock(&lock);
    GraphicsSwitch *setting = find_switch(key);
    int handled = 1;
    int mode_index;
    char extra;
    if (!strcasecmp(key, "VeilResolutionCount"))
        snprintf(value, 8, "%d", resolution_count);
    else if (sscanf(key, "VeilResolutionWidth%d%c", &mode_index, &extra) == 1 &&
             mode_index >= 0 && mode_index < resolution_count)
        snprintf(value, 8, "%d", resolutions[mode_index].width);
    else if (sscanf(key, "VeilResolutionHeight%d%c", &mode_index, &extra) == 1 &&
             mode_index >= 0 && mode_index < resolution_count)
        snprintf(value, 8, "%d", resolutions[mode_index].height);
    else if (!strcasecmp(key, setting_key))
        snprintf(value, 8, "%d", requested);
    else if (!strcasecmp(key, active_key))
        snprintf(value, 8, "%d", active);
    else if (setting)
        snprintf(value, 8, "%d", atomic_load(&setting->enabled));
    else if (!strcasecmp(key, "VeilRenderResolution"))
        snprintf(value, 8, "%d", requested_resolution);
    else if (!strcasecmp(key, "VeilRenderResolutionActive"))
        snprintf(value, 8, "%d", active_resolution);
    else if (!strcasecmp(key, "VeilUpscalerMode"))
        snprintf(value, 8, "%d", atomic_load_explicit(&upscaler_mode, memory_order_relaxed));
    else if (!strcasecmp(key, "Veil3DScale"))
        snprintf(value, 8, "%d", atomic_load_explicit(&scale_3d_level, memory_order_relaxed));
    else if (!strcasecmp(key, "VeilTitleContentLeft")) {
        int left = 178;
        int menu_width = 720 * display_width / display_height;
        // A native narrow backbuffer has no presentation crop to move the
        // title content left. Match the inset of the cropped widescreen title.
        if (active_resolution == native_resolution && menu_width < 1280)
            left -= (1280 - menu_width) * 3 / 8;
        // left only moves down from 178; the upper bound keeps the value within
        // the 8-byte buffer even for out-of-range display sizes.
        snprintf(value, 8, "%d", left < 60 ? 60 : left > 178 ? 178 : left);
    } else if (!strcasecmp(key, "VeilOptionsWidth")) {
        int width = 720 * display_width / display_height;
        snprintf(value, 8, "%d", width >= 1080 && width < 1280 ? width : 1280);
    } else if (!strcasecmp(key, "VeilDisplayWidth"))
        snprintf(value, 8, "%d", display_width);
    else if (!strcasecmp(key, "VeilDisplayHeight"))
        snprintf(value, 8, "%d", display_height);
    else
        handled = 0;
    pthread_mutex_unlock(&lock);
    return handled;
}

// Called with lock held to serialize the preference update and its rename.
static int save_setting(const char *path, const char *value)
{
    if (!path[0])
        return 0;

    char temporary[PATH_MAX + sizeof ".tmp"];
    snprintf(temporary, sizeof temporary, "%s.tmp", path);
    FILE *file = fopen(temporary, "w");
    if (!file)
        return 0;

    int ok = fprintf(file, "%s\n", value) > 0;
    ok = fclose(file) == 0 && ok;
    ok = ok && rename(temporary, path) == 0;
    if (!ok)
        unlink(temporary);
    return ok;
}

int veil_upscaler_set_mode(int mode)
{
    if (mode < OA_UPSCALE_NONE || mode > OA_UPSCALE_SGSR2)
        return 0;
    pthread_mutex_lock(&lock);
    char value[4];
    snprintf(value, sizeof value, "%d", mode);
    int ok = upscaler_path[0] ? save_setting(upscaler_path, value) : 1;
    if (ok)
        atomic_store(&upscaler_mode, mode);
    pthread_mutex_unlock(&lock);
    return ok;
}

int veil_3d_scale_set_level(int level)
{
    if (level < 0 || level > 3)
        return 0;
    pthread_mutex_lock(&lock);
    char value[4];
    snprintf(value, sizeof value, "%d", level);
    int ok = scale_3d_path[0] ? save_setting(scale_3d_path, value) : 1;
    if (ok)
        atomic_store(&scale_3d_level, level);
    pthread_mutex_unlock(&lock);
    return ok;
}

int veil_native_scaling_write(const char *section, const char *key, const char *value)
{
    if (!section || !key || strcasecmp(section, "DEFAULT"))
        return -1;
    int resolution = !strcasecmp(key, "VeilRenderResolution");
    int upscaler = !strcasecmp(key, "VeilUpscalerMode");
    int scale_3d = !strcasecmp(key, "Veil3DScale");
    GraphicsSwitch *setting = find_switch(key);
    if (!resolution && !upscaler && !scale_3d && !setting && strcasecmp(key, setting_key))
        return -1;
    if (!value || !*value) return 0;
    char *end;
    errno = 0;
    long parsed = strtol(value, &end, 10);
    if (errno || *end || parsed < 0 || parsed > INT_MAX) return 0;
    int preset = (int)parsed;

    pthread_mutex_lock(&lock);
    int count = resolution ? resolution_count : (upscaler || scale_3d) ? 4 : setting ? 2 : PRESET_COUNT;
    if (preset >= count) {
        pthread_mutex_unlock(&lock);
        return 0;
    }
    int ok;
    if (resolution) {
        char dimensions[64];
        snprintf(dimensions, sizeof dimensions, "%dx%d", resolutions[preset].width, resolutions[preset].height);
        ok = save_setting(resolution_path, dimensions);
        if (ok)
            requested_resolution = preset;
    } else if (upscaler) {
        char mode_value[4];
        snprintf(mode_value, sizeof mode_value, "%d", preset);
        ok = save_setting(upscaler_path, mode_value);
        if (ok)
            atomic_store(&upscaler_mode, preset);
    } else if (scale_3d) {
        char scale_value[4];
        snprintf(scale_value, sizeof scale_value, "%d", preset);
        ok = save_setting(scale_3d_path, scale_value);
        if (ok)
            atomic_store(&scale_3d_level, preset);
    } else if (setting) {
        ok = save_setting(setting->path, preset ? "1" : "0");
        if (ok)
            atomic_store(&setting->enabled, preset);
    } else {
        char percent[4];
        snprintf(percent, sizeof percent, "%d", percentages[preset]);
        ok = save_setting(settings_path, percent);
        if (ok)
            requested = preset;
    }
    pthread_mutex_unlock(&lock);
    return ok;
}
