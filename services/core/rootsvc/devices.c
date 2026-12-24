/**
 * @file
 * @brief The device service.
 */

#include "rootsvc.h"
#include <proto/device.h>
#include <string.h>
#include <zuzu/handle.h>
#include <zuzu/zuzu.h>

_Static_assert(sizeof(g_bootinfo->devs[0].compatible) <= DEVICE_COMPAT_LEN,
               "a compatible string fits a request");

/** @brief Finds the device a request asks for; false if there is none. */
static bool FindDevice(const DeviceGetRequest *req, uint32_t *index)
{
    uint32_t skip = req->nth;
    for (uint32_t i = 0; i < req->count; i++) {
        for (uint32_t d = 0; d < g_bootinfo->dev_count; d++) {
            if (strncmp(req->compat[i], g_bootinfo->devs[d].compatible, DEVICE_COMPAT_LEN) != 0)
                continue;
            if (skip-- == 0) {
                *index = d;
                return true;
            }
        }
    }
    return false;
}

static Err OpGet(Request *r, const void *msg)
{
    const DeviceGetRequest *req = msg;
    if (req->count == 0 || req->count > DEVICE_COMPAT_MAX)
        return ERR_BADARG;
    DeviceGetReply rep = {.status = ZUZU_OK};
    if (!FindDevice(req, &rep.index))
        return ERR_NOENT;
    return ReplyWithHandle(r, &rep, sizeof(rep), DEVICE_HANDLE_BASE + (Handle)rep.index,
                           PERM_MAP | PERM_WRITE | PERM_CNTL);
}

static const Op g_ops[] = {
    {DEVICE_GET, sizeof(DeviceGetRequest), 0, OpGet},
};

Err DevicesStart(Loop *loop)
{
    static Server server;
    TRY(StartServer(&server, loop, &(ServerSpec){.ops = g_ops, .op_count = OP_COUNT(g_ops)}));
    Handle port;
    TRY(CopyHandle(server.port, PERM_SEND, &port));
    Err rc = NameAdd(DEVICE_SERVICE, &port);
    CloseHandle(&port);
    return rc;
}
