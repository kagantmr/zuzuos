zuzu_add_program(fsd
  LIBS zuzu::block zuzu::msg zuzu::time zuzu::util
  SOURCES
    backend/fat.c
    fatfs/diskio.c
    fatfs/ff.c
    fatfs/ffunicode.c
    main.c)
