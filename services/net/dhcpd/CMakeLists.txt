zuzu_add_program(dhcpd
  LIBS zuzu::msg zuzu::util zuzu::net
  SOURCES main.c dhcpserver.c)
