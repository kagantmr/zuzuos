/**
 * @file
 * @brief The services rootsvc itself provides.
 */

#ifndef ROOTSVC_H
#define ROOTSVC_H

#include <msg/server.h>
#include <zuzu/bootinfo.h>

/** @brief The boot information; set before the services start. */
extern const BootInfo *g_bootinfo;

/** @brief Serves names on the port at NAME_PORT. */
Err NamesStart(Loop *loop);

/**
 * @brief Registers a service.
 *
 * @param[in]     name Its name.
 * @param[in,out] port Its port; taken over on success.
 * @return ZUZU_OK, ERR_DUPLICATE if a live service has the name, or another error code.
 */
Err NameAdd(const char *name, Handle *port);

/** @brief Serves devices and registers the service; the names must be running. */
Err DevicesStart(Loop *loop);

#endif /* ROOTSVC_H */
