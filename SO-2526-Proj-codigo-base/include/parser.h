#ifndef PARSER_H
#define PARSER_H
#include "board.h"
void parser_reset(void);
void parse_line(char *buffer, const char *levels_dir);
void parser_apply_to_board(board_t *board);
#endif