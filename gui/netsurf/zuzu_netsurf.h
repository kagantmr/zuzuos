/**
 * @file
 * @brief Glue shared between the zuzuOS parts of the NetSurf port.
 */

#ifndef ZUZU_NETSURF_H
#define ZUZU_NETSURF_H

#include <stdint.h>
#include <zgfx/win.h>

/** @brief What ResolverLookup() found. */
typedef enum {
    RESOLVE_DONE,    /**< The address is in @c ip. */
    RESOLVE_PENDING, /**< A query is out; ask again after ResolverPoll(). */
    RESOLVE_FAILED,  /**< The name does not resolve, or no DNS server answered. */
} ResolveStatus;

/**
 * @brief Looks up a host name's IPv4 address without blocking.
 *
 * Dotted-quad names resolve at once. Other names are answered from the cache or sent to the DNS
 * server netd reports.
 *
 * @param[in]  host Host name.
 * @param[out] ip   The address, with the first octet in the low byte, when RESOLVE_DONE.
 * @return What was found.
 */
ResolveStatus ResolverLookup(const char *host, uint32_t *ip);

/** @brief Reads DNS answers that have arrived and resends queries that went unanswered. */
void ResolverPoll(void);

struct nsfb_s;
struct plot_style_s;

/**
 * @brief Draws a path; the framebuffer frontend's path plotter.
 *
 * @param[in] nsfb      Surface to draw on, within its clip rectangle.
 * @param[in] style     Fill colour, stroke colour and stroke width.
 * @param[in] p         Commands (enum path_command) and their coordinates.
 * @param[in] n         Number of elements in @p p.
 * @param[in] transform Matrix from path to surface coordinates: {a, b, c, d, e, f}.
 */
void PathPlot(struct nsfb_s *nsfb, const struct plot_style_s *style, const float *p, unsigned int n,
              const float transform[6]);

/**
 * @brief Makes NetSurf copy to and paste from wm's clipboard.
 *
 * @param[in] conn Connection to wm; must stay valid.
 */
void UseZuzuClipboard(const WinConn *conn);

#endif
