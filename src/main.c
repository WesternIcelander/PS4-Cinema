// Cinema: plays a video behind custom maps that come with one (GoldHEN plugin). Never depends on FPFCMode, and stays
// harmless without CustomMaps.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <GoldHEN.h>
#include <orbis/libkernel.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "custommaps.h"
#include "download.h"
#include "fsutil.h"
#include "log.h"
#include "menu.h"
#include "player.h"
#include "videoconfig.h"
#include "preview.h"
#include "recon.h"

#define attr_public __attribute__((visibility("default")))
// GoldHEN calls the plugin entry points with a misaligned stack; realign so -O2 SSE stores do not fault.
#define attr_entry __attribute__((force_align_arg_pointer))
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))

attr_public const char *g_pluginName = "cinema";
attr_public const char *g_pluginDesc = "Videos behind custom maps for Beat Saber (CUSA12878)";
attr_public const char *g_pluginAuth = "Siggi";
attr_public uint32_t g_pluginVersion = CN_VERSION;

#define GAME_TITLE_ID "CUSA12878"

// --- Tick: Zenject MonoKernel.Update, post (every frame, main thread) --------------------------------------------

typedef void (*method0_fn)(void *self, const MethodInfo *mi);
static method0_fn orig_tick;
static custommaps_menu_flow_coordinator_fn g_menu_fc;
static uint64_t g_start_us;
static int g_recon; // the step 1 test runs only if /data/beatsaber/cinema/recon exists

static void hook_tick(void *self, const MethodInfo *mi)
{
    orig_tick(self, mi);
    // The main menu is up once CustomMaps has its flow coordinator; without CustomMaps, a minute after start.
    int menu_ready = g_menu_fc ? g_menu_fc() != NULL : sceKernelGetProcessTime() - g_start_us > 60u * 1000000u;
    if (g_recon)
        recon_tick(menu_ready);
    player_tick();
    menu_tick();
    preview_tick();
}

// Runs on the game's main thread right after il2cpp_init returns, before any managed code.
static void on_runtime_ready(void)
{
    uintptr_t addr = bridge_method_addr(NULL, "Zenject", "MonoKernel", "Update", 0);
    if (!addr || !hook_install("MonoKernel::Update", addr, (void *)hook_tick, (void **)&orig_tick))
        LOG("MonoKernel.Update hook failed: staying idle");
    else {
        if (player_install_hooks() != 0)
            LOG("gameplay hooks failed: no videos in levels");
        menu_install_hooks();
        preview_install_hooks();
    }
}

static void *attr_entry main_thread(void *arg)
{
    g_start_us = sceKernelGetProcessTime();
    g_recon = fs_file_size(CN_PRIVATE_DIR "/recon") >= 0;
    download_start();
    if (!bridge_start(120 * 1000, on_runtime_ready))
        LOG("IL2CPP bridge unavailable: staying idle");
    else if (!bridge_wait_ready(120 * 1000))
        LOG("IL2CPP not ready: staying idle");
    else
        LOG("ready");

    // Plugins load in plugins.ini order: CustomMaps may come after us, so look for it a few times.
    custommaps_api_version_fn cm = NULL;
    for (int i = 0; i < 60 && !cm; i++) {
        cm = (custommaps_api_version_fn)custommaps_find("custommaps_api_version");
        if (!cm)
            sceKernelUsleep(1000 * 1000);
    }
    if (cm) {
        LOG("CustomMaps: API version %d", cm());
        g_menu_fc = (custommaps_menu_flow_coordinator_fn)custommaps_find("custommaps_menu_flow_coordinator");
        menu_set_flow_fn((void *)g_menu_fc);
        custommaps_add_menu_button_fn add = (custommaps_add_menu_button_fn)custommaps_find("custommaps_add_menu_button");
        if (add && add("Cinema", menu_open_settings, NULL) != 0)
            LOG("CustomMaps: no room for the Cinema button");
        if (cm() >= 3)
            player_set_level_folder_fn(custommaps_find("custommaps_level_folder"));
        videoconfig_set_hash_fn(custommaps_find("custommaps_map_hash")); // bundled configs (step 7)
    } else {
        LOG("CustomMaps: not loaded");
    }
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
