zuzu_add_program(zzsh
  LIBS zuzu::fs zuzu::net zuzu::util
  SOURCES
    edit.c
    exec.c
    main.c
    parse.c
    tftp.c
    vars.c)
