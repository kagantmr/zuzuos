/**
 * @file
 * @brief The services rootsvc itself provides.
 */

#ifndef ROOTSVC_H
#define ROOTSVC_H

#include <msg/server.h>
#include <zuzu/bootinfo.h>
#include <util/spawn.h>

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

/** @brief The part of @p path after the last slash. */
const char *BaseName(const char *path);

/** @brief A program for monsvc to start. */
typedef struct {
    const char *path;  /**< Its path. */
    const char *argv;  /**< Strings, back to back. */
    size_t argv_len;   /**< Bytes in argv. */
    uint32_t argc;     /**< Strings in argv. */
    SpawnAttr attr;    /**< Priorities. */
    const void *image; /**< Image in the initrd or NULL to use image_obj. */
    Handle image_obj;  /**< Memory object with the image */
    size_t image_size; /**< Image size in bytes. */
    bool unique;       /**< Refuse if a program with this name runs. */
    bool restart;      /**< Manifest flag to restart the space or not. */
} MonProgram;

/** @brief Creates monsvc's port and starts its thread. */
Err StartMonitor(void);

/** @brief Has monsvc start a program. */
Err MonitorProgram(const MonProgram *program);

#endif /* ROOTSVC_H */
