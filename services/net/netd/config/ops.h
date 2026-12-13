/**
 * @file ops.h
 *
 * @brief NETD_* configuration and query calls from ifconfig, netctl and other clients.
 */

#ifndef NETD_OPS_H
#define NETD_OPS_H

#include <zuzu/zuzu.h>

/**
 * @brief Answers one NETD_* call that is not a socket session call.
 * @param call The call, with its message in the message box; the reply goes out through CtlReply.
 */
void OpsHandleCall(const PortWaitResult *call);

#endif
