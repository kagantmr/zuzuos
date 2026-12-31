zuzu_add_program(tlstest
  LIBC newlib
  LIBS zuzu::net zuzu::tls zuzu::util
  SOURCES main.c)
