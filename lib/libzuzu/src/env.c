/**
 * @file
 * @brief The environment a zcrt program was started with.
 */

#include <zuzu/env.h>
#include <zuzu/stdio_core.h>

#pragma weak StdioSetTtyAlias

/** @brief The environment array that follows argv. */
static char **g_envp;

void __zcrt_env_init(int argc, char **argv)
{
    if (argc > 0 && argv)
        g_envp = argv + argc + 1;
    const char *tty = EnvGet("TTY");
    if (tty && tty[0] && StdioSetTtyAlias)
        StdioSetTtyAlias(tty);
}

const char *EnvGet(const char *name)
{
    size_t len = __builtin_strlen(name);
    for (uint32_t i = 0; g_envp && g_envp[i]; i++) {
        if (__builtin_strncmp(g_envp[i], name, len) == 0 && g_envp[i][len] == '=')
            return g_envp[i] + len + 1;
    }
    return NULL;
}

const char *EnvAt(uint32_t index)
{
    if (!g_envp)
        return NULL;
    for (uint32_t i = 0; i < index; i++) {
        if (!g_envp[i])
            return NULL;
    }
    return g_envp[index];
}
