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

static int backup_exists = 0;
static board_t backup_board;
static int backup_points = 0;
static int backup_control = 0;
static char backup_level_file[256]; 


static void free_board_arrays(board_t *b) {
    if (!b) return;
    free(b->board);
    b->board = NULL;
    free(b->pacmans);
    b->pacmans = NULL;
    free(b->ghosts);
    b->ghosts = NULL;
}

static void clear_backup(void) {
    if (!backup_exists) return;
    free_board_arrays(&backup_board);
    memset(&backup_board, 0, sizeof(backup_board));
    backup_exists = 0;
    backup_points = 0;
    backup_level_file[0] = '\0'; // <- limpar nome do nível
}

/* cria cópia profunda (deep copy) do estado atual */
static void create_backup_from(board_t *src, int points, const char *level_file) {
    if (backup_exists) return;

    memset(&backup_board, 0, sizeof(backup_board));

    backup_board.width  = src->width;
    backup_board.height = src->height;
    backup_board.tempo  = src->tempo;
    backup_board.n_pacmans = src->n_pacmans;
    backup_board.n_ghosts  = src->n_ghosts;

    strncpy(backup_board.level_name, src->level_name, sizeof(backup_board.level_name)-1);
    strncpy(backup_board.pacman_file, src->pacman_file, sizeof(backup_board.pacman_file)-1);
    for (int i = 0; i < MAX_GHOSTS; i++) {
        strncpy(backup_board.ghosts_files[i], src->ghosts_files[i],
                sizeof(backup_board.ghosts_files[i]) - 1);
    }

    size_t n_cells = (size_t)src->width * (size_t)src->height;
    if (n_cells > 0) {
        backup_board.board = calloc(n_cells, sizeof(*backup_board.board));
        memcpy(backup_board.board, src->board, n_cells * sizeof(*backup_board.board));
    }

    if (src->n_pacmans > 0) {
        backup_board.pacmans = calloc(src->n_pacmans, sizeof(*backup_board.pacmans));
        memcpy(backup_board.pacmans, src->pacmans,
               src->n_pacmans * sizeof(*backup_board.pacmans));
    }

    if (src->n_ghosts > 0) {
        backup_board.ghosts = calloc(src->n_ghosts, sizeof(*backup_board.ghosts));
        memcpy(backup_board.ghosts, src->ghosts,
               src->n_ghosts * sizeof(*backup_board.ghosts));
    }

    backup_points = points;
    strncpy(backup_level_file, level_file, sizeof(backup_level_file)-1);
    backup_level_file[sizeof(backup_level_file)-1] = '\0';
    backup_exists = 1;
}

/* restaura o estado guardado para o game_board */
static void restore_backup_to(board_t *dst, int *points) {
    if (!backup_exists) return;

    free_board_arrays(dst);

    dst->width  = backup_board.width;
    dst->height = backup_board.height;
    dst->tempo  = backup_board.tempo;
    dst->n_pacmans = backup_board.n_pacmans;
    dst->n_ghosts  = backup_board.n_ghosts;

    strncpy(dst->level_name, backup_board.level_name, sizeof(dst->level_name)-1);
    strncpy(dst->pacman_file, backup_board.pacman_file, sizeof(dst->pacman_file)-1);
    for (int i = 0; i < MAX_GHOSTS; i++) {
        strncpy(dst->ghosts_files[i], backup_board.ghosts_files[i],
                sizeof(dst->ghosts_files[i]) - 1);
    }

    size_t n_cells = (size_t)dst->width * (size_t)dst->height;
    if (n_cells > 0) {
        dst->board = calloc(n_cells, sizeof(*dst->board));
        memcpy(dst->board, backup_board.board, n_cells * sizeof(*dst->board));
    }

    if (dst->n_pacmans > 0) {
        dst->pacmans = calloc(dst->n_pacmans, sizeof(*dst->pacmans));
        memcpy(dst->pacmans, backup_board.pacmans,
               dst->n_pacmans * sizeof(*dst->pacmans));
    }

    if (dst->n_ghosts > 0) {
        dst->ghosts = calloc(dst->n_ghosts, sizeof(*dst->ghosts));
        memcpy(dst->ghosts, backup_board.ghosts,
               dst->n_ghosts * sizeof(*dst->ghosts));
    }

    if (points) *points = backup_points;
}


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

    if (pacman->n_moves == 0) { // input do utilizador
        command_t c; 
        c.command = get_input();

        if (c.command == '\0')
            return CONTINUE_PLAY;

        c.turns = 1;
        c.turns_left = 1;  // se ainda não tiveres, podes inicializar aqui
        play = &c;
    }
    else { // movimentos pré-definidos do ficheiro .p
        play = &pacman->moves[pacman->current_move % pacman->n_moves];
    }

    debug("KEY %c\n", play->command);

    // Q: sair do jogo
    if (play->command == 'Q') {
        return QUIT_GAME;
    }

    // G: criar checkpoint (backup)
    if (play->command == 'G') {
    debug("PLAY_BOARD: RECEBI TECLA G (backup_exists=%d)\n", backup_exists);
    if (backup_control == 0) { // Permite criar apenas uma vez durante o jogo
        backup_control = 1;
        return CREATE_BACKUP;
    }
    // Se o backup já existir, não faz nada
    debug("Backup já foi criado, não pode criar outro.\n");
    return CONTINUE_PLAY;
    }



    int result = move_pacman(game_board, 0, play);
    if (result == REACHED_PORTAL) {
        return NEXT_LEVEL;
    }

    if (result == DEAD_PACMAN) {
        // se houver backup, voltamos ao estado guardado
        if (backup_exists) {   // <- variável global em game.c
            return LOAD_BACKUP;
        }
        return QUIT_GAME;
    }
    
    for (int i = 0; i < game_board->n_ghosts; i++) {
        ghost_t* ghost = &game_board->ghosts[i];
        move_ghost(game_board, i, &ghost->moves[ghost->current_move % ghost->n_moves]);
    }

    if (!game_board->pacmans[0].alive) {
        if (backup_exists) {
            return LOAD_BACKUP;
        }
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
    memset(&game_board, 0, sizeof(game_board));


    DIR *directory;
    struct dirent *entry;

    directory = opendir(levels_dir);
    if (directory == NULL){
        dprintf(STDOUT_FILENO, "Erro ao abrir a diretoria levels\n");
        return 1;
    }

    char caminho[1024];
    int need_restore = 0;
    // Itera os ficheiros tal como aparecem; processa só os .lvl
    while (!end_game && (entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        if (!strstr(entry->d_name, ".lvl"))
            continue;

        snprintf(caminho, sizeof(caminho), "%s/%s", levels_dir, entry->d_name);
        
        if (need_restore && strcmp(entry->d_name, backup_level_file) != 0) {
            debug("Saltando nível %s (procurando %s)\n", entry->d_name, backup_level_file);
            continue;
        }

        // POSIX: ler ficheiro e enviar linhas ao parser
        parse_level_file_posix(caminho, levels_dir);

        parser_apply_to_board(&game_board);

        load_level(&game_board, accumulated_points);

        if (need_restore) {
            restore_backup_to(&game_board, &accumulated_points);
            need_restore = 0;
            debug("Backup restaurado para nível %s\n", entry->d_name);
        }

        draw_board(&game_board, DRAW_MENU);
        refresh_screen();

        while (true) {

            int result = play_board(&game_board);

            /* ======== TECLA G → CRIAR BACKUP ======== */
            if (result == CREATE_BACKUP) {

                if (!backup_exists) {
                    pid_t pid = fork();

                    if (pid == 0) {
                        // Processo filho → só para cumprir enunciado
                        _exit(0);
                    }
                    else if (pid > 0) {
                        // Processo pai → guarda o estado do jogo
                        create_backup_from(&game_board, accumulated_points, entry->d_name);
                        debug("Backup criado no nível %s\n", entry->d_name);
                    }
                }

                // não avança o jogo
                continue;
            }

            /* ======== MORTE → RESTAURAR BACKUP ======== */
            if (result == LOAD_BACKUP) {

                if (backup_exists) {
                    // Limpar o nível atual
                    unload_level(&game_board);
                    
                    // Reiniciar o readdir para o início
                    rewinddir(directory);
                    need_restore = 1; // Ativar flag de restauro
                    
                    debug("Morte detectada, voltando ao nível %s\n", backup_level_file);
                    break; // Sai do loop interno para recarregar níveis
                }
                else {
                    // sem backup → comportamento normal
                    screen_refresh(&game_board, DRAW_GAME_OVER);
                    sleep_ms(game_board.tempo);
                    accumulated_points = game_board.pacmans[0].points;
                    print_board(&game_board);
                    unload_level(&game_board);
                    end_game = true;
                    break;
                }
            }

            /* ======== PASSAR DE NÍVEL ======== */
            if (result == NEXT_LEVEL) {
                screen_refresh(&game_board, DRAW_WIN);
                sleep_ms(game_board.tempo);
                accumulated_points = game_board.pacmans[0].points;
                print_board(&game_board);
                unload_level(&game_board);
                break; // passa ao próximo nível
            }

            /* ======== SAIR DO JOGO NORMALMENTE ======== */
            if (result == QUIT_GAME) {
                screen_refresh(&game_board, DRAW_GAME_OVER);
                sleep_ms(game_board.tempo);
                accumulated_points = game_board.pacmans[0].points;
                print_board(&game_board);
                unload_level(&game_board);
                end_game = true;
                clear_backup();
                break;
            }

            /* ======== JOGO NORMAL ======== */
            screen_refresh(&game_board, DRAW_MENU);
            accumulated_points = game_board.pacmans[0].points;
        }

    }
    closedir(directory);

    terminal_cleanup();

    close_debug_file();

    return 0;
}