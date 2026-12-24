/**
 * @file
 * @brief Client side of rndsvc.
 */

#include <msg/client.h>
#include <rnd/rnd.h>
#include <string.h>

Err GetRandom(Handle port, void *buf, size_t len)
{
    if (len > RND_DATA_MAX)
        return ERR_OVERFLOW;
    RndGetRequest req = {.op = RND_GET, .len = (uint32_t)len};
    RndGetReply rep;
    CallSpec call = {.req = &req,
                     .req_len = sizeof(req),
                     .rep = &rep,
                     .rep_size = sizeof(rep),
                     .rep_min = (uint32_t)(offsetof(RndGetReply, data) + len)};
    TRY(CallServiceEx(port, &call));
    if (rep.len != len)
        return ERR_MALFORMED;
    memcpy(buf, rep.data, len);
    return ZUZU_OK;
}

Err AddEntropy(Handle port, RndSource source, uint32_t credit, const void *buf, size_t len)
{
    if (len > RND_DATA_MAX)
        return ERR_OVERFLOW;
    RndAddRequest req = {.op = RND_ADD, .source = source, .credit = credit, .len = (uint32_t)len};
    memcpy(req.data, buf, len);
    return CallService(port, &req, (uint32_t)(offsetof(RndAddRequest, data) + len), NULL, 0);
}

Err GetRandomStatus(Handle port, RndStatusReply *out)
{
    ProtoRequest req = {.op = RND_STATUS};
    return CallService(port, &req, sizeof(req), out, sizeof(*out));
}
