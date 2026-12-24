#ifndef DRIVERS_GENETV5DRV_NETD_H
#define DRIVERS_GENETV5DRV_NETD_H

#include <loop/loop.h>
#include <stdbool.h>

/** @brief Give the interface to netd; @p on_bell runs when netd has frames or a new filter. */
Err ConnectToNetd(Loop *loop, LoopFn on_bell);
/** @brief Hand received frames to netd; true if more are waiting. */
bool NetdRx(void);
/** @brief Hand queued frames from netd to the hardware; ERR_BUSY if some had to wait. */
Err NetdTx(void);
/** @brief Tell netd g_genet.link_up. */
void NetdReportLink(void);
/** @brief Copy the driver counters into the ones netd reads. */
void NetdSyncStats(void);
/** @brief Program the MAC address filter for broadcasts and our own address only. */
void NetdInitFilter(void);
/** @brief Program the MAC address filter if netd changed it. */
void NetdApplyFilter(void);

#endif /* DRIVERS_GENETV5DRV_NETD_H */
