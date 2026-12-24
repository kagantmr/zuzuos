/**
 * @file
 * @brief Client side of mboxdrv.
 */

#include <mbox/mbox.h>
#include <msg/client.h>
#include <string.h>

Err SendMboxProperty(Handle port, uint32_t tag, void *value, uint32_t buf_len, uint32_t req_len,
                     uint32_t *resp_len)
{
    if (buf_len > MBOX_VALUE_MAX || req_len > buf_len)
        return ERR_BADARG;
    MboxRequest req = {.op = MBOX_PROPERTY, .tag = tag, .buf_len = buf_len, .req_len = req_len};
    memcpy(req.value, value, req_len);
    MboxReply rep;
    CallSpec call = {.req = &req,
                     .req_len = (uint32_t)offsetof(MboxRequest, value) + req_len,
                     .rep = &rep,
                     .rep_size = sizeof(rep),
                     .rep_min = offsetof(MboxReply, value)};
    TRY(CallServiceEx(port, &call));
    uint32_t n = rep.resp_len < buf_len ? rep.resp_len : buf_len;
    if (call.rep_len < offsetof(MboxReply, value) + n)
        return ERR_MALFORMED;
    memcpy(value, rep.value, n);
    if (resp_len)
        *resp_len = rep.resp_len;
    return ZUZU_OK;
}

Err GetMboxMac(Handle port, uint8_t mac[6])
{
    uint8_t buf[8] = {0};
    TRY(SendMboxProperty(port, MBOX_TAG_GET_MAC, buf, sizeof(buf), 0, NULL));
    memcpy(mac, buf, 6);
    return ZUZU_OK;
}
