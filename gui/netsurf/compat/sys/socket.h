#ifndef ZUZU_COMPAT_SYS_SOCKET_H
#define ZUZU_COMPAT_SYS_SOCKET_H

#include <stdint.h>
#include <errno.h>
#include <sys/types.h>

typedef uint32_t socklen_t;
typedef uint16_t sa_family_t;

#define AF_UNSPEC 0
#define AF_INET 2
#define AF_INET6 10

struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};

#endif
