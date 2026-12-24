zuzu_add_program(netd
  LIBS zuzu::dev zuzu::fs zuzu::net zuzu::rnd zuzu::util zuzu::ztask zuzu::monocypher
  SOURCES
    api/session.c
    api/socket.c
    apps/dns.c
    apps/echo.c
    base/netrand.c
    base/timer.c
    base/txframe.c
    ctl/attach.c
    ctl/cfgfile.c
    ctl/ctl.c
    ctl/netcfg.c
    ctl/ops.c
    ipv4/arp.c
    ipv4/dhcp.c
    ipv4/icmp.c
    ipv4/ip.c
    ipv4/nat.c
    ipv4/reasm.c
    ipv4/route.c
    main.c
    netif/eth.c
    netif/netif.c
    netif/netmq.c
    tcp/tcp.c
    tcp/tcp_in.c
    tcp/tcp_opts.c
    tcp/tcp_out.c
    tcp/tcp_pcb.c
    udp/port.c
    udp/udp.c)

target_include_directories(netd PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
