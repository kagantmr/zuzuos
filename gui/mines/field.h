/**
 * @file
 * @brief The rules of Minesweeper, without any drawing.
 */

#ifndef MINES_FIELD_H
#define MINES_FIELD_H

#include <stdbool.h>
#include <stdint.h>

#define FIELD_MAX_COLS 30
#define FIELD_MAX_ROWS 16

/** @brief One square. */
typedef struct {
    bool mine;
    bool open;
    bool flag;
    uint8_t near; /**< Mines in the squares around it. */
} Cell;

/** @brief How a game stands. */
typedef enum { FIELD_NEW, FIELD_PLAYING, FIELD_WON, FIELD_LOST } FieldState;

/** @brief A game. */
typedef struct {
    int cols;
    int rows;
    int mines;
    int flags;
    int closed;     /**< Squares not open yet. */
    int hit;        /**< Index of the mine that ended the game, or -1. */
    FieldState state;
    uint32_t seed;
    Cell cells[FIELD_MAX_COLS * FIELD_MAX_ROWS];
} Field;

/** @brief Starts a game. Mines are laid at the first OpenCell(), never next to it. */
void StartField(Field *f, int cols, int rows, int mines, uint32_t seed);

/** @brief Opens a square, and those around it while there are no mines near. */
void OpenCell(Field *f, int col, int row);

/** @brief Opens the squares around an open number that has as many flags around it. */
void OpenAround(Field *f, int col, int row);

/** @brief Puts a flag on a closed square or takes it off. */
void ToggleFlag(Field *f, int col, int row);

#endif /* MINES_FIELD_H */
