zuzu_add_program(rootsvc
  LIBS zuzu::msg zuzu::fs zuzu::log zuzu::util zuzu::ztask
  SOURCES
    devices.c
    main.c
    names.c
    monsvc.c)
