#include <gfx/client.h>
#include <stdio.h>
#include <stdlib.h>
#include <zuzu/zuzu.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        GfxInfo info;
        Err rc = GetDisplayInfo(&info);
        if (rc != ZUZU_OK) {
            printf("vt: %s\n", StrToError(rc));
            return 1;
        }
        printf("vt%u\n", info.vt);
        return 0;
    }

    char *end;
    unsigned long n = strtoul(argv[1], &end, 10);
    if (*end != '\0' || n == 0 || n > GFX_MAX_VTS) {
        printf("usage: vt [1-%u]\n", GFX_MAX_VTS);
        return 1;
    }
    Err rc = SwitchDisplay((uint32_t)n);
    if (rc != ZUZU_OK) {
        printf("vt: %s\n", StrToError(rc));
        return 1;
    }
    return 0;
}
