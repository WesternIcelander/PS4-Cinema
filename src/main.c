// Cinema: plays a video behind custom maps that come with one (GoldHEN plugin). Skeleton: loads into the game, starts
// the IL2CPP bridge and reports whether CustomMaps is loaded. Never depends on FPFCMode.

#include <stdint.h>
#include <string.h>

#include <GoldHEN.h>
#include <orbis/libkernel.h>

#include "bridge/il2cpp_bridge.h"
#include "custommaps.h"
#include "log.h"

#define attr_public __attribute__((visibility("default")))
// GoldHEN calls the plugin entry points with a misaligned stack; realign so -O2 SSE stores do not fault.
#define attr_entry __attribute__((force_align_arg_pointer))
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))

attr_public const char *g_pluginName = "cinema";
attr_public const char *g_pluginDesc = "Videos behind custom maps for Beat Saber (CUSA12878)";
attr_public const char *g_pluginAuth = "Siggi";
attr_public uint32_t g_pluginVersion = CN_VERSION;

#define GAME_TITLE_ID "CUSA12878"

// Runs on the game's main thread right after il2cpp_init returns, before any managed code.
static void on_runtime_ready(void)
{
}

static void *attr_entry main_thread(void *arg)
{
    if (!bridge_start(120 * 1000, on_runtime_ready))
        LOG("IL2CPP bridge unavailable: staying idle");
    else if (!bridge_wait_ready(120 * 1000))
        LOG("IL2CPP not ready: staying idle");
    else
        LOG("ready");

    custommaps_api_version_fn cm = (custommaps_api_version_fn)custommaps_find("custommaps_api_version");
    if (cm)
        LOG("CustomMaps: API version %d", cm());
    else
        LOG("CustomMaps: not loaded");
    LOG("main thread done");
    scePthreadExit(NULL);
    return NULL;
}

int32_t attr_public attr_entry plugin_load(int32_t argc, const char *argv[])
{
    struct proc_info info;
    memset(&info, 0, sizeof(info));
    int have_info = sys_sdk_proc_info(&info) == 0;
    // Only touch the log file inside the game, so other titles never truncate it.
    if (!have_info || strcmp(info.titleid, GAME_TITLE_ID) == 0)
        log_open();
    if (have_info) {
        LOG("loaded v%x (%s) into %s %s pid=%d", CN_VERSION, CN_GIT_REV, info.titleid, info.version, info.pid);
        if (strcmp(info.titleid, GAME_TITLE_ID) != 0) {
            LOG("not %s, staying idle", GAME_TITLE_ID);
            return 0;
        }
    } else {
        LOG("loaded v%x (%s), sys_sdk_proc_info failed", CN_VERSION, CN_GIT_REV);
    }

    OrbisPthread thread;
    int rc = scePthreadCreate(&thread, NULL, main_thread, NULL, "cinema_main");
    if (rc != 0)
        LOG("scePthreadCreate failed: 0x%x", rc);
    return 0;
}

int32_t attr_public attr_entry plugin_unload(int32_t argc, const char *argv[])
{
    LOG("unloaded");
    return 0;
}

int32_t attr_module_hidden module_start(int64_t argc, const void *args) { return 0; }
int32_t attr_module_hidden module_stop(int64_t argc, const void *args) { return 0; }
