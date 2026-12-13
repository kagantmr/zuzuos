zuzu_add_program(netd
  LIBS zuzu::dev zuzu::net zuzu::util zuzu::ztask
  SOURCES
    api/session.c
    api/socket.c
    apps/dns.c
    apps/echo.c
    config/attach.c
    config/ctl.c
    config/ops.c
    core/netrand.c
    core/timer.c
    core/txframe.c
    ipv4/arp.c
    ipv4/dhcp.c
    ipv4/icmp.c
    ipv4/ip.c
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
