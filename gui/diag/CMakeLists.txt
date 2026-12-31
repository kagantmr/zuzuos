zuzu_add_program(diag
  LIBS zuzu::fs zuzu::gfx zuzu::log zuzu::lvgl zuzu::net zuzu::util zuzu::zgfx
  SOURCES
    disk.c
    logs.c
    main.c
    memory.c
    network.c
    system.c)
