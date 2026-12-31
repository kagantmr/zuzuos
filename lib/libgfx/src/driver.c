/**
 * @file
 * @brief Display driver side of gfxsvc.
 */

#include <gfx/driver.h>
#include <zuzu/handle.h>
#include <zuzu/zuzu.h>

Err OpenDisplayDriver(GfxDrv *drv, const GfxDrvSpec *spec)
{
    *drv = (GfxDrv){0};
    GfxDrvStartRequest req = {.op = SESSION_START, .mode = spec->mode};
    CallSpec start = {.req = &req,
                      .req_len = sizeof(req),
                      .give = spec->fb >= 0 ? &spec->fb : NULL,
                      .give_perms = PERM_MAP | PERM_WRITE};
    TRY(OpenConnection(&drv->conn, &(ConnSpec){.service = GFXDRV_SERVICE,
                                               .timeout = TIMEOUT_INFINITE,
                                               .shm_size = sizeof(GfxDrvShm),
                                               .start = &start,
                                               .loop = spec->loop,
                                               .on_bell = spec->on_bell,
                                               .ctx = spec->ctx}));
    drv->shm = drv->conn.shm.ptr;
    return ZUZU_OK;
}

Err NotifyDisplayDriver(const GfxDrv *drv) { return NotifyConnection(&drv->conn); }

void CloseDisplayDriver(GfxDrv *drv)
{
    CloseConnection(&drv->conn);
    drv->shm = NULL;
}
