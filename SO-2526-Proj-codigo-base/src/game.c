#include "board.h"
#include "display.h"
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <stdio.h>      
#include <string.h>

#define CONTINUE_PLAY 0
#define NEXT_LEVEL 1
#define QUIT_GAME 2
#define LOAD_BACKUP 3
#define CREATE_BACKUP 4
#define MAX_SIZE_COMMAND 256

void screen_refresh(board_t * game_board, int mode) {
    debug("REFRESH\n");
    draw_board(game_board, mode);
    refresh_screen();
    if(game_board->tempo != 0)
        sleep_ms(game_board->tempo);       
}

int play_board(board_t * game_board) {
    pacman_t* pacman = &game_board->pacmans[0];
    command_t* play;
    if (pacman->n_moves == 0) { // if is user input
        command_t c; 
        c.command = get_input();

        if(c.command == '\0')
            return CONTINUE_PLAY;

        c.turns = 1;
        play = &c;
    }
    else { // else if the moves are pre-defined in the file
        // avoid buffer overflow wrapping around with modulo of n_moves
        // this ensures that we always access a valid move for the pacman
        play = &pacman->moves[pacman->current_move%pacman->n_moves];
    }

    debug("KEY %c\n", play->command);

    if (play->command == 'Q') {
        return QUIT_GAME;
    }

    int result = move_pacman(game_board, 0, play);
    if (result == REACHED_PORTAL) {
        // Next level
        return NEXT_LEVEL;
    }

    if(result == DEAD_PACMAN) {
        return QUIT_GAME;
    }
    
    for (int i = 0; i < game_board->n_ghosts; i++) {
        ghost_t* ghost = &game_board->ghosts[i];
        // avoid buffer overflow wrapping around with modulo of n_moves
        // this ensures that we always access a valid move for the ghost
        move_ghost(game_board, i, &ghost->moves[ghost->current_move%ghost->n_moves]);
    }

    if (!game_board->pacmans[0].alive) {
        return QUIT_GAME;
    }      

    return CONTINUE_PLAY;  
}

int main(int argc, char** argv) {
    if (argc != 2) {
        printf("Usage: %s <level_directory>\n", argv[0]);       //qunado perde-mos aparece isto
        return 1;// TODO receive inputs
    }
    
    const char *levels_dir = argv[1];
    // Random seed for any random movements
    srand((unsigned int)time(NULL));

    open_debug_file("debug.log");

    terminal_init();
    
    int accumulated_points = 0;
    bool end_game = false;
    board_t game_board;

    DIR *directory;                                                 //adicionei
    struct dirent *entry;                                           //adicionei

    directory = opendir(levels_dir);                                  //adicionei

    if (directory == NULL){                                         //adicionei
        printf("Erro ao abrir a diretoria levels");
        return 1;
    }

    char caminho[MAX_SIZE_COMMAND];

// Itera os ficheiros tal como aparecem; processa só os .lvl
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        // filtra apenas .lvl
        if (!strstr(entry->d_name, ".lvl"))
            continue;

        // constrói caminho completo usando a diretoria recebida
        snprintf(caminho, sizeof(caminho), "%s/%s", levels_dir, entry->d_name);

        FILE *f = fopen(caminho, "r");
        if (!f) {
            printf("Erro ao abrir ficheiro: %s\n", caminho);
            continue;
        }
        parser_reset();
        // envia cada linha para o parser (stub externo)
        char buffer[MAX_SIZE_COMMAND];
        while (fgets(buffer, sizeof(buffer), f)) {
            parse_line(buffer);
        }
        fclose(f);

        parser_apply_to_board(&game_board);
        // carrega e desenha o nível
        load_level(&game_board, accumulated_points);
        
        draw_board(&game_board, DRAW_MENU);
        refresh_screen();

        // joga este nível até NEXT_LEVEL ou QUIT_GAME
        while (true) {
            int result = play_board(&game_board);

            if (result == NEXT_LEVEL) {
                screen_refresh(&game_board, DRAW_WIN);
                sleep_ms(game_board.tempo);
                accumulated_points = game_board.pacmans[0].points;
                print_board(&game_board);
                unload_level(&game_board);
                break; // passa ao próximo .lvl do diretório
            }

            if (result == QUIT_GAME) {
                screen_refresh(&game_board, DRAW_GAME_OVER);
                sleep_ms(game_board.tempo);
                accumulated_points = game_board.pacmans[0].points;
                print_board(&game_board);
                unload_level(&game_board);
                end_game = true;
                break; // termina o jogo
            }

            screen_refresh(&game_board, DRAW_MENU);
            accumulated_points = game_board.pacmans[0].points;
        }

        if (end_game) break;
    }

    closedir(directory);

    terminal_cleanup();

    close_debug_file();

    return 0;
}
