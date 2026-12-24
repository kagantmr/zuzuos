zuzu_add_program(genetv5drv
  LIBS zuzu::driver zuzu::mbox zuzu::net zuzu::util
  SOURCES
    hw.c
    irq.c
    main.c
    mdio.c
    netd.c
    phy.c
    rx.c
    tx.c)
