/**
 * @file echo.h
 *
 * @brief UDP echo service (RFC 862) on port 7.
 */

#ifndef NETD_ECHO_H
#define NETD_ECHO_H

/** @brief Binds the echo handler to UDP port 7. */
void EchoInit(void);

#endif
