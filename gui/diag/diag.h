/**
 * @file
 * @brief The pages of Diagnostics. Each Build function fills a page and starts its own timers.
 */

#ifndef DIAG_DIAG_H
#define DIAG_DIAG_H

#include <zgfx/zz_theme.h>

/** @brief What this machine is and what runs on it. */
void BuildSystem(lv_obj_t *page);

/** @brief Memory in use, now and over the last minute. */
void BuildMemory(lv_obj_t *page);
/** @brief Recolours the memory chart after a theme change. */
void RethemeMemory(void);

/** @brief Space on the SD card, what takes it up, and how fast it reads. */
void BuildDisk(lv_obj_t *page);

/** @brief The network interface, its traffic and its driver's counters. */
void BuildNetwork(lv_obj_t *page);
/** @brief Recolours the traffic chart after a theme change. */
void RethemeNetwork(void);

/** @brief The system log as it grows. */
void BuildLogs(lv_obj_t *page);

#endif /* DIAG_DIAG_H */
