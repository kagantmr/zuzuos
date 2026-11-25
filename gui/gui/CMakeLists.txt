zuzu_add_program(gui
  LIBS zuzu::dev zuzu::fs zuzu::lvgl zuzu::net zuzu::util
  SOURCES
    app_memory.c
    app_netdiag.c
    app_term.c
    desktop.c
    main.c)
