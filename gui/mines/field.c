#include "field.h"

#include <stddef.h>
#include <string.h>

static Cell *At(Field *f, int col, int row)
{
    if (col < 0 || row < 0 || col >= f->cols || row >= f->rows)
        return NULL;
    return &f->cells[(row * f->cols) + col];
}

static uint32_t Random(Field *f, uint32_t below)
{
    f->seed ^= f->seed << 13;
    f->seed ^= f->seed >> 17;
    f->seed ^= f->seed << 5;
    return (uint32_t)(((uint64_t)f->seed * below) >> 32);
}

void StartField(Field *f, int cols, int rows, int mines, uint32_t seed)
{
    memset(f, 0, sizeof(*f));
    f->cols = cols;
    f->rows = rows;
    f->mines = mines;
    f->closed = cols * rows;
    f->hit = -1;
    f->seed = seed ? seed : 1u;
}

static void LayMines(Field *f, int col, int row)
{
    int left = f->mines;
    while (left > 0) {
        int c = (int)Random(f, (uint32_t)f->cols);
        int r = (int)Random(f, (uint32_t)f->rows);
        Cell *cell = At(f, c, r);
        if (cell->mine || (c >= col - 1 && c <= col + 1 && r >= row - 1 && r <= row + 1))
            continue;
        cell->mine = true;
        left--;
        for (int y = r - 1; y <= r + 1; y++) {
            for (int x = c - 1; x <= c + 1; x++) {
                Cell *n = At(f, x, y);
                if (n)
                    n->near++;
            }
        }
    }
    f->state = FIELD_PLAYING;
}

void OpenCell(Field *f, int col, int row)
{
    static int16_t queue[FIELD_MAX_COLS * FIELD_MAX_ROWS];
    Cell *cell = At(f, col, row);
    if (!cell || cell->open || cell->flag || f->state >= FIELD_WON)
        return;
    if (f->state == FIELD_NEW)
        LayMines(f, col, row);
    if (cell->mine) {
        f->state = FIELD_LOST;
        f->hit = (int)(cell - f->cells);
        return;
    }
    int head = 0;
    int tail = 0;
    cell->open = true;
    queue[tail++] = (int16_t)(cell - f->cells);
    while (head < tail) {
        int i = queue[head++];
        f->closed--;
        if (f->cells[i].near)
            continue;
        for (int y = (i / f->cols) - 1; y <= (i / f->cols) + 1; y++) {
            for (int x = (i % f->cols) - 1; x <= (i % f->cols) + 1; x++) {
                Cell *n = At(f, x, y);
                if (!n || n->open || n->flag)
                    continue;
                n->open = true;
                queue[tail++] = (int16_t)(n - f->cells);
            }
        }
    }
    if (f->closed == f->mines)
        f->state = FIELD_WON;
}

void OpenAround(Field *f, int col, int row)
{
    const Cell *cell = At(f, col, row);
    if (!cell || !cell->open || cell->near == 0 || f->state != FIELD_PLAYING)
        return;
    int flags = 0;
    for (int y = row - 1; y <= row + 1; y++) {
        for (int x = col - 1; x <= col + 1; x++) {
            const Cell *n = At(f, x, y);
            flags += n && n->flag;
        }
    }
    if (flags != cell->near)
        return;
    for (int y = row - 1; y <= row + 1; y++) {
        for (int x = col - 1; x <= col + 1; x++)
            OpenCell(f, x, y);
    }
}

void ToggleFlag(Field *f, int col, int row)
{
    Cell *cell = At(f, col, row);
    if (!cell || cell->open || f->state >= FIELD_WON)
        return;
    cell->flag = !cell->flag;
    f->flags += cell->flag ? 1 : -1;
}
