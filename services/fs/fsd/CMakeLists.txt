zuzu_add_program(fsd
  LIBS zuzu::block zuzu::dev zuzu::fs zuzu::time zuzu::util
  SOURCES
    backend/fat.c
    fatfs/diskio.c
    fatfs/ff.c
    fatfs/ffunicode.c
    main.c
    tables.c)
