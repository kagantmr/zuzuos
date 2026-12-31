zuzu_add_program(wm
  LIBS zuzu::dev zuzu::gfx zuzu::util zuzu::zgfx
  SOURCES
    anim.c
    compose.c
    input.c
    main.c
    server.c
    splash.c)
set_source_files_properties(compose.c PROPERTIES COMPILE_OPTIONS -O3)
