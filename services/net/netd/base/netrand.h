#ifndef NETRAND_H
#define NETRAND_H

#include "base/globals.h"
#include <zuzu/types.h>

Err NetRandInit(void);
uint32_t NetRandU32(void);

#endif // NETRAND_H