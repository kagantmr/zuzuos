/**
 * @file
 * @brief Recognising pictures by name.
 */

#include <ctype.h>
#include <img/image.h>
#include <string.h>

bool IsImageName(const char *name)
{
    static const char *const kEndings[] = {".png", ".jpg", ".jpeg", ".bmp"};
    const char *slash = strrchr(name, '/');
    /* macOS keeps a file's extra attributes on a FAT disk as "._" and its name. */
    if (strncmp(slash ? slash + 1 : name, "._", 2) == 0)
        return false;
    size_t len = strlen(name);
    for (size_t i = 0; i < sizeof(kEndings) / sizeof(kEndings[0]); i++) {
        size_t n = strlen(kEndings[i]);
        if (len <= n)
            continue;
        size_t k = 0;
        while (k < n && tolower((unsigned char)name[len - n + k]) == kEndings[i][k])
            k++;
        if (k == n)
            return true;
    }
    return false;
}
