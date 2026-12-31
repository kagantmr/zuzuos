/**
 * @file
 * @brief The Litterbox: deleted files, kept until it is emptied.
 */

#include <litter/litter.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zuzu/zuzu.h>

/** @brief Last number an item can get. */
#define MAX_NUMBER 99999999U
/** @brief Room for an item's path. */
#define ITEM_PATH_MAX 32
/** @brief Ends the name of the file that says where an item came from. */
#define NOTE_SUFFIX ".txt"

/**
 * @brief Writes the path of an item or its note.
 *
 * @param[out] out Receives the path.
 * @param[in] number The item's number.
 * @param[in] suffix NOTE_SUFFIX for the note, or an empty string.
 */
static void ItemPath(char out[ITEM_PATH_MAX], uint32_t number, const char *suffix)
{
    snprintf(out, ITEM_PATH_MAX, LITTER_DIR "/%08u%s", (unsigned)number, suffix);
}

/**
 * @brief Tells whether there is something at a path.
 *
 * @param[in,out] c An attached connection.
 * @param[in] path The path.
 * @return true if there is.
 */
static bool Exists(FsdConn *c, const char *path) { return GetFileStat(c, path, NULL) == ZUZU_OK; }

/**
 * @brief Tells whether a name is the folder itself or its parent.
 *
 * @param[in] name The name.
 * @return true for "." and "..".
 */
static bool IsDots(const char *name) { return strcmp(name, ".") == 0 || strcmp(name, "..") == 0; }

/**
 * @brief Writes where an item came from.
 *
 * @param[in,out] c An attached connection.
 * @param[in] note Path of the item's note.
 * @param[in] text Path the item was deleted from.
 * @return ZUZU_OK, or an error code.
 */
static Err WriteNote(FsdConn *c, const char *note, const char *text)
{
    uint32_t fd;
    TRY(OpenFile(c, note, FSD_MODE_WRITE | FSD_MODE_CREATE_ALWAYS, &fd));
    uint32_t len = (uint32_t)strlen(text);
    uint32_t put = 0;
    Err rc = WriteFile(c, fd, text, len, &put);
    Err closed = CloseFile(c, fd);
    if (rc == ZUZU_OK && put != len)
        rc = ERR_IO;
    return rc != ZUZU_OK ? rc : closed;
}

/**
 * @brief Reads where an item came from.
 *
 * @param[in,out] c An attached connection.
 * @param[in] note Path of the item's note.
 * @param[out] out Receives the path the item was deleted from.
 * @return ZUZU_OK, or an error code.
 */
static Err ReadNote(FsdConn *c, const char *note, char out[FSD_PATH_MAX])
{
    uint32_t fd;
    TRY(OpenFile(c, note, FSD_MODE_READ, &fd));
    uint32_t got = 0;
    Err rc = ReadFile(c, fd, out, FSD_PATH_MAX - 1, &got);
    CloseFile(c, fd);
    out[got] = '\0';
    if (rc == ZUZU_OK && out[0] != '/')
        rc = ERR_MALFORMED;
    return rc;
}

Err MoveToLitter(FsdConn *c, const char *path)
{
    size_t dir = strlen(LITTER_DIR);
    if (path[0] != '/' || path[1] == '\0' || strlen(path) >= FSD_PATH_MAX ||
        (strncmp(path, LITTER_DIR, dir) == 0 && (path[dir] == '\0' || path[dir] == '/')))
        return ERR_BADARG;
    if (!Exists(c, LITTER_DIR))
        TRY(MakeDirectory(c, LITTER_DIR));

    char item[ITEM_PATH_MAX];
    char note[ITEM_PATH_MAX];
    uint32_t number = 0;
    do {
        if (number++ == MAX_NUMBER)
            return ERR_BUSY;
        ItemPath(item, number, "");
        ItemPath(note, number, NOTE_SUFFIX);
    } while (Exists(c, item) || Exists(c, note));

    Err rc = WriteNote(c, note, path);
    if (rc == ZUZU_OK)
        rc = RenameFile(c, path, item);
    if (rc != ZUZU_OK)
        (void)DeleteFile(c, note);
    return rc;
}

Err ListLitter(FsdConn *c, LitterItem *out, uint32_t max, uint32_t *count)
{
    *count = 0;
    if (!Exists(c, LITTER_DIR))
        return ZUZU_OK;
    static FsdDirEntry ent;
    uint32_t got = 0;
    for (uint32_t i = 0; *count < max; i++) {
        TRY(ReadDirectory(c, LITTER_DIR, i, &ent, 1, &got));
        if (got == 0)
            break;
        char *end;
        LitterItem *item = &out[*count];
        item->number = (uint32_t)strtoul(ent.name, &end, 10);
        if (end == ent.name || *end != '\0')
            continue;
        item->size = ent.size;
        item->type = ent.type;
        char note[ITEM_PATH_MAX];
        ItemPath(note, item->number, NOTE_SUFFIX);
        if (ReadNote(c, note, item->from) != ZUZU_OK)
            snprintf(item->from, sizeof(item->from), "/%u", (unsigned)item->number);
        (*count)++;
    }
    return ZUZU_OK;
}

/**
 * @brief Creates the folders above a path that are missing.
 *
 * @param[in,out] c An attached connection.
 * @param[in] path The path.
 * @return ZUZU_OK, or an error code.
 */
static Err MakeParents(FsdConn *c, const char *path)
{
    char dir[FSD_PATH_MAX];
    strcpy(dir, path);
    for (char *p = strchr(dir + 1, '/'); p; p = strchr(p + 1, '/')) {
        *p = '\0';
        if (!Exists(c, dir))
            TRY(MakeDirectory(c, dir));
        *p = '/';
    }
    return ZUZU_OK;
}

Err RestoreLitter(FsdConn *c, const LitterItem *item)
{
    if (Exists(c, item->from))
        return ERR_DUPLICATE;
    TRY(MakeParents(c, item->from));
    char path[ITEM_PATH_MAX];
    ItemPath(path, item->number, "");
    TRY(RenameFile(c, path, item->from));
    ItemPath(path, item->number, NOTE_SUFFIX);
    (void)DeleteFile(c, path);
    return ZUZU_OK;
}

/**
 * @brief Deletes a folder and what is in it, stopping at the first failure.
 *
 * @param[in,out] c An attached connection.
 * @param[in,out] path The folder, in a FSD_PATH_MAX buffer that is extended while it works.
 * @return ZUZU_OK, or the first error.
 */
static Err DeleteTree(FsdConn *c, char *path)
{
    size_t len = strlen(path);
    uint32_t skip = 0;
    for (;;) {
        static FsdDirEntry ent;
        uint32_t got = 0;
        TRY(ReadDirectory(c, path, skip, &ent, 1, &got));
        if (got == 0)
            return DeleteFile(c, path);
        if (IsDots(ent.name)) {
            skip++;
            continue;
        }
        int n = snprintf(path + len, FSD_PATH_MAX - len, "/%s", ent.name);
        if (n < 0 || (size_t)n >= FSD_PATH_MAX - len) {
            path[len] = '\0';
            return ERR_BADARG;
        }
        Err rc = ent.type == FSD_TYPE_DIR ? DeleteTree(c, path) : DeleteFile(c, path);
        path[len] = '\0';
        if (rc != ZUZU_OK)
            return rc;
    }
}

Err EmptyLitter(FsdConn *c)
{
    if (!Exists(c, LITTER_DIR))
        return ZUZU_OK;
    char path[FSD_PATH_MAX] = LITTER_DIR;
    return DeleteTree(c, path);
}

bool IsLitterEmpty(FsdConn *c)
{
    static FsdDirEntry ent;
    uint32_t got = 0;
    if (!Exists(c, LITTER_DIR))
        return true;
    for (uint32_t i = 0; ReadDirectory(c, LITTER_DIR, i, &ent, 1, &got) == ZUZU_OK && got; i++) {
        if (!IsDots(ent.name))
            return false;
    }
    return true;
}
