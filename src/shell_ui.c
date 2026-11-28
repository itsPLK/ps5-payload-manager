/* PS5 shell helpers used after autoload (#145).
 * Ported from ps5-unified-autoloader's return-to-home, which is based on the
 * Return-to-Home mechanism by LightningMods / etaHEN. PS5-only: host tests stub
 * these functions instead of compiling this file. */
#include "shell_ui.h"
#include "pldmgr.h"
#include "process_mgr.h"

#include <ps5/kernel.h>
#include <stdint.h>
#include <string.h>

#define BROWSER_PROCESS "SceNKWebProcess"
#define SHELL_UI_UTIL_MODULE "/system_ex/common_ex/lib/libSceShellUIUtil.sprx"
#define HOME_URI "pshomeui:navigateToHome?bootCondition=psButton"

typedef struct {
    unsigned int size;
    uint32_t userId;
} SceShellUIUtilLaunchByUriParam;

extern int sceKernelLoadStartModule(const char *path, size_t args, const void *argp,
                                    uint32_t flags, const void *pOpt, int *pRes);
extern int sceUserServiceGetForegroundUser(int *userId);
extern int sceUserServiceGetInitialUser(int *userId);

int ps5_browser_running(void) {
    return process_find_pid(BROWSER_PROCESS) > 0;
}

int ps5_return_to_home(void) {
    /* User Service is initialized once in main() at startup. */
    int module = sceKernelLoadStartModule(SHELL_UI_UTIL_MODULE, 0, NULL, 0, NULL, NULL);
    if (module < 0) {
        pldmgr_log("[PLDMGR] Return to home: loading ShellUIUtil failed (0x%08x)\n", module);
        return -1;
    }
    int (*initialize)(void) =
        (int (*)(void))kernel_dynlib_dlsym(-1, (uint32_t)module, "sceShellUIUtilInitialize");
    int (*launch_by_uri)(const char *, SceShellUIUtilLaunchByUriParam *) =
        (int (*)(const char *, SceShellUIUtilLaunchByUriParam *))kernel_dynlib_dlsym(-1, (uint32_t)module, "sceShellUIUtilLaunchByUri");
    if (!initialize || !launch_by_uri) {
        pldmgr_log("[PLDMGR] Return to home: ShellUIUtil symbols not found\n");
        return -1;
    }

    SceShellUIUtilLaunchByUriParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    initialize();
    if (sceUserServiceGetForegroundUser((int *)&param.userId) || param.userId == 0 || param.userId == (uint32_t)-1)
        sceUserServiceGetInitialUser((int *)&param.userId);

    int result = launch_by_uri(HOME_URI, &param);
    if (result) pldmgr_log("[PLDMGR] Return to home: launch returned 0x%08x\n", result);
    return result ? -1 : 0;
}
