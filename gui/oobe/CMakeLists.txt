zuzu_add_program(oobe
  LIBS zuzu::fs zuzu::lvgl zuzu::net zuzu::zgfx
  SOURCES main.c)
target_include_directories(oobe PRIVATE ${CMAKE_SOURCE_DIR}/gui)
