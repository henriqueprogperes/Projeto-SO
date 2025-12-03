#include "board.h"
#include "display.h"
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <string.h>
#include <fcntl.h>   // open
#include <sys/types.h>
#include <sys/stat.h>
#include <parser.h>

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

// Leitura POSIX de um ficheiro e envio linha-a-linha para parse_line
static void parse_level_file_posix(const char *path, const char *levels_dir) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;

    char buf[4096];
    char line[MAX_SIZE_COMMAND];
    size_t line_len = 0;

    ssize_t nread;
    parser_reset();

    while ((nread = read(fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < nread; i++) {
            char c = buf[i];
            if (c == '\r') continue;
            if (c == '\n') {
                line[line_len] = '\0';
                parse_line(line, levels_dir);
                line_len = 0;
            } else {
                if (line_len + 1 < sizeof(line)) {
                    line[line_len++] = c;
                }
            }
        }
    }
    // última linha sem \n
    if (line_len > 0) {
        line[line_len] = '\0';
        parse_line(line, levels_dir);
    }

    close(fd);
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
        play = &pacman->moves[pacman->current_move%pacman->n_moves];
    }

    debug("KEY %c\n", play->command);

    if (play->command == 'Q') {
        return QUIT_GAME;
    }

    int result = move_pacman(game_board, 0, play);
    if (result == REACHED_PORTAL) {
        return NEXT_LEVEL;
    }

    if(result == DEAD_PACMAN) {
        return QUIT_GAME;
    }
    
    for (int i = 0; i < game_board->n_ghosts; i++) {
        ghost_t* ghost = &game_board->ghosts[i];
        move_ghost(game_board, i, &ghost->moves[ghost->current_move%ghost->n_moves]);
    }

    if (!game_board->pacmans[0].alive) {
        return QUIT_GAME;
    }      

    return CONTINUE_PLAY;  
}

int main(int argc, char** argv) {
    if (argc != 2) {
        dprintf(STDOUT_FILENO, "Usage: %s <level_directory>\n", argv[0]);
        return 1;
    }
    
    const char *levels_dir = argv[1];
    srand((unsigned int)time(NULL));

    open_debug_file("debug.log");

    terminal_init();
    
    int accumulated_points = 0;
    bool end_game = false;
    board_t game_board;

    DIR *directory;
    struct dirent *entry;

    directory = opendir(levels_dir);
    if (directory == NULL){
        dprintf(STDOUT_FILENO, "Erro ao abrir a diretoria levels\n");
        return 1;
    }

    char caminho[1024];

    // Itera os ficheiros tal como aparecem; processa só os .lvl
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        if (!strstr(entry->d_name, ".lvl"))
            continue;

        snprintf(caminho, sizeof(caminho), "%s/%s", levels_dir, entry->d_name);

        // POSIX: ler ficheiro e enviar linhas ao parser
        parse_level_file_posix(caminho, levels_dir);

        parser_apply_to_board(&game_board);

        load_level(&game_board, accumulated_points);
        draw_board(&game_board, DRAW_MENU);
        refresh_screen();

        while (true) {
            int result = play_board(&game_board);

            if (result == NEXT_LEVEL) {
                screen_refresh(&game_board, DRAW_WIN);
                sleep_ms(game_board.tempo);
                accumulated_points = game_board.pacmans[0].points;
                print_board(&game_board);
                unload_level(&game_board);
                break;
            }

            if (result == QUIT_GAME) {
                screen_refresh(&game_board, DRAW_GAME_OVER);
                sleep_ms(game_board.tempo);
                accumulated_points = game_board.pacmans[0].points;
                print_board(&game_board);
                unload_level(&game_board);
                end_game = true;
                break;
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