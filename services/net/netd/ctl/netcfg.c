#include "ctl/netcfg.h"

const NetCfg netcfg_default = {
    .ifs =
        {
            {.name = "eth0", .flags = NETD_IF_F_DHCP | NETD_IF_F_NAT | NETD_IF_F_FORWARD},
            {.name = "pwire0",
             .ip = CFG_IP(192, 168, 50, 1),
             .prefix_len = 24,
             .flags = NETD_IF_F_FORWARD},
        },
};
