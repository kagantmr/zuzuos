/**
 * @file
 * @brief The Litterbox: deleted files, kept until it is emptied.
 *
 * Each item is a number in LITTER_DIR, next to a .txt file of the same number with the path it came
 * from.
 */

#ifndef LITTER_LITTER_H
#define LITTER_LITTER_H

#include <fs/fsd_client.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Name of the folder in the root that holds deleted files. */
#define LITTER_NAME ".litterbox"
/** @brief The folder that holds deleted files. */
#define LITTER_DIR "/" LITTER_NAME

/** @brief A deleted file or folder. */
typedef struct {
    uint32_t number;         /**< Its number in the Litterbox. */
    uint32_t size;           /**< File size in bytes. */
    uint8_t type;            /**< An FsdFileType. */
    char from[FSD_PATH_MAX]; /**< Path it was deleted from. */
} LitterItem;

/**
 * @brief Moves a file or folder to the Litterbox.
 *
 * @param[in,out] c An attached connection.
 * @param[in] path Full path of what to move.
 * @return ZUZU_OK, ERR_BADARG for the root or the Litterbox itself, ERR_BUSY if the file is
 * open, or an error code.
 */
Err MoveToLitter(FsdConn *c, const char *path);

/**
 * @brief Lists what is in the Litterbox.
 *
 * @param[in,out] c An attached connection.
 * @param[out] out Receives the items.
 * @param[in] max Room in @p out.
 * @param[out] count Receives the number of items.
 * @return ZUZU_OK, or an error code.
 */
Err ListLitter(FsdConn *c, LitterItem *out, uint32_t max, uint32_t *count);

/**
 * @brief Moves an item back to where it came from, creating missing folders.
 *
 * @param[in,out] c An attached connection.
 * @param[in] item The item.
 * @return ZUZU_OK, ERR_DUPLICATE if something else has that path now, or an error code.
 */
Err RestoreLitter(FsdConn *c, const LitterItem *item);

/**
 * @brief Deletes everything in the Litterbox for good.
 *
 * @param[in,out] c An attached connection.
 * @return ZUZU_OK, or the first error.
 */
Err EmptyLitter(FsdConn *c);

/**
 * @brief Tells whether there is nothing in the Litterbox.
 *
 * @param[in,out] c An attached connection.
 * @return true if it is empty.
 */
bool IsLitterEmpty(FsdConn *c);

#ifdef __cplusplus
}
#endif

#endif /* LITTER_LITTER_H */
