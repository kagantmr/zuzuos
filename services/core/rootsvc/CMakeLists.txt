zuzu_add_program(rootsvc
  LIBS zuzu::dev zuzu::fs zuzu::log zuzu::util zuzu::ztask
  SOURCES
    devsvc.c
    main.c
    nsvc.c)
