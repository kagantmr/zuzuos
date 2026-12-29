/**
 * @file
 * @brief Service side of block drivers.
 */

#include <block/server.h>

/**
 * @brief Handles BLOCK_OPEN.
 *
 * @param[in] r   The call.
 * @param[in] msg The request.
 * @return As an OpFn.
 */
static Err OnOpen(Request *r, const void *msg)
{
    (void)msg;
    const BlockSpec *spec = r->server->spec.ctx;
    BlockOpenReply rep = {.buf_size = (uint32_t)spec->buf.size,
                          .block_size = BLOCK_BYTES,
                          .block_count = spec->block_count};
    return ReplyWithHandle(r, &rep, sizeof(rep), spec->buf.mem, PERM_MAP | PERM_WRITE);
}

/**
 * @brief Handles BLOCK_READ and BLOCK_WRITE.
 *
 * @param[in] r   The call.
 * @param[in] msg The request.
 * @return As an OpFn.
 */
static Err OnTransfer(Request *r, const void *msg)
{
    const BlockSpec *spec = r->server->spec.ctx;
    const BlockRequest *req = msg;
    if (req->count == 0 || req->count > spec->buf.size / BLOCK_BYTES)
        return ERR_BADARG;
    return spec->transfer(spec->ctx, r->op == BLOCK_WRITE, req->lba, req->count);
}

/** @brief The ops every block driver serves. */
static const Op kOps[] = {
    {BLOCK_OPEN, sizeof(ProtoRequest), 0, OnOpen},
    {BLOCK_READ, sizeof(BlockRequest), 0, OnTransfer},
    {BLOCK_WRITE, sizeof(BlockRequest), 0, OnTransfer},
};

Err StartBlockServer(BlockServer *bs, Loop *loop, const BlockSpec *spec)
{
    bs->spec = *spec;
    ServerSpec server = {
        .name = spec->name, .ops = kOps, .op_count = OP_COUNT(kOps), .ctx = &bs->spec};
    return StartServer(&bs->server, loop, &server);
}
