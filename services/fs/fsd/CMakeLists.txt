zuzu_add_program(fsd
  LIBS zuzu::dev zuzu::fs zuzu::util
  SOURCES
    backend/fat.c
    fatfs/diskio.c
    fatfs/ff.c
    fatfs/ffunicode.c
    main.c
    tables.c)
