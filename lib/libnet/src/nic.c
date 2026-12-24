/**
 * @file
 * @brief Network driver side of netd.
 */

#include <net/nic.h>
#include <proto/name.h>
#include <string.h>

Err OpenNicDriver(NicDrv *drv, const NicDrvSpec *spec)
{
    *drv = (NicDrv){0};
    char service[NAME_MAX_LEN];
    const char *netd = spec->service ? spec->service : NET_SERVICE;
    size_t len = strlen(netd);
    if (len + sizeof(NIC_SERVICE_SUFFIX) > sizeof(service))
        return ERR_OVERFLOW;
    memcpy(service, netd, len);
    memcpy(service + len, NIC_SERVICE_SUFFIX, sizeof(NIC_SERVICE_SUFFIX));

    NicStartRequest req = {
        .op = SESSION_START, .type = spec->type, .key = spec->key, .link_down = spec->link_down};
    memcpy(req.mac, spec->mac, sizeof(req.mac));
    NicStartReply rep;
    CallSpec start = {.req = &req, .req_len = sizeof(req), .rep = &rep, .rep_size = sizeof(rep)};
    TRY(OpenConnection(&drv->conn, &(ConnSpec){.service = service,
                                               .timeout = TIMEOUT_INFINITE,
                                               .shm_size = NIC_SHM_BYTES,
                                               .start = &start,
                                               .loop = spec->loop,
                                               .on_bell = spec->on_bell,
                                               .ctx = spec->ctx}));
    drv->shm = drv->conn.shm.ptr;
    memcpy(drv->name, rep.name, sizeof(drv->name));
    drv->name[sizeof(drv->name) - 1] = '\0';
    return ZUZU_OK;
}

Err PushNicFrame(NicDrv *drv, const void *frame, uint32_t len)
{
    volatile uint32_t *stat = drv->shm->stats.stat;
    Err rc = PushPacket(&drv->shm->rx, frame, len);
    if (rc == ZUZU_OK) {
        stat[NIC_STAT_RX_PACKETS]++;
        drv->pushed = true;
    } else {
        stat[rc == ERR_BUFFULL ? NIC_STAT_RX_RING_FULL : NIC_STAT_RX_OVERSIZE]++;
    }
    return rc;
}

void FlushNicFrames(NicDrv *drv)
{
    if (drv->pushed)
        NotifyConnection(&drv->conn);
    drv->pushed = false;
}

void SetNicLink(NicDrv *drv, bool up)
{
    drv->shm->stats.link_down = !up;
    NotifyConnection(&drv->conn);
}

bool GetNicFilter(NicDrv *drv, NicFilter *out)
{
    uint32_t seq = __atomic_load_n(&drv->shm->filter_seq, __ATOMIC_ACQUIRE);
    if (seq == drv->filter_seq)
        return false;
    drv->filter_seq = seq;
    *out = drv->shm->filter;
    if (out->mcast_count > NIC_MCAST_MAX)
        out->mcast_count = NIC_MCAST_MAX;
    return true;
}

void CloseNicDriver(NicDrv *drv)
{
    CloseConnection(&drv->conn);
    drv->shm = NULL;
}
