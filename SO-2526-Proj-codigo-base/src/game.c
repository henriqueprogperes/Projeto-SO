//game.c

#include "board.h"
#include "display.h"
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <string.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <parser.h>
#include <sys/wait.h>
#include "parser.h"
#include <pthread.h>

#define CONTINUE_PLAY 0
#define NEXT_LEVEL 1
#define QUIT_GAME 2
#define CREATE_BACKUP 4
#define MAX_SIZE_COMMAND 256

static int backup_control = 0;
static int backup_used = 0;


pthread_mutex_t trinco = PTHREAD_MUTEX_INITIALIZER;
static int game_running = 1;
static int game_result = CONTINUE_PLAY;

static void parse_level_file_posix(const char *path, const char *levels_dir) {

    int fd = open(path, O_RDONLY);      //abre o ficheiro em Read Only

    if (fd < 0) return;

    char buf[4096];
    char line[MAX_SIZE_COMMAND];
    size_t line_len = 0;        //guarda o tamanho da linha lida

    ssize_t nread;              //número de bytes lidos
    parser_reset();

    while ((nread = read(fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < nread; i++) {
            char c = buf[i];
            if (c == '\r') continue;
            if (c == '\n') {        //verifica se é nova linha, se for o caso, termina a string e chama o parser
                line[line_len] = '\0';
                parse_line(line, levels_dir);
                line_len = 0;
            } else {                //senão, adiciona o caracter ao buffer da linha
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

void screen_refresh(board_t * game_board, int mode) {
    debug("REFRESH\n");
    draw_board(game_board, mode);
    refresh_screen();
    if(game_board->tempo != 0)
        sleep_ms(game_board->tempo);       
}

typedef struct {
    board_t* board;
    int pacman_index;
} pacman_thread_args_t;

typedef struct {
    board_t* board;
    int ghost_index;
} ghost_thread_args_t;

typedef struct {
    board_t* board;
} draw_thread_args_t;

void* pacman_thread_fn(void* arg) {
    pacman_thread_args_t* args = (pacman_thread_args_t*)arg;
    board_t* board = args->board;
    pacman_t* pacman = &board->pacmans[args->pacman_index];
    
    while (game_running) {
        command_t* play;
        
        pthread_mutex_lock(&trinco);
        
        if (!game_running) {
            pthread_mutex_unlock(&trinco);
            break;
        }
        
        if (!pacman->alive) {
            game_result = DEAD_PACMAN;
            game_running = 0;
            pthread_mutex_unlock(&trinco);
            break;
        }
        
        // Se Pacman é controlado pelo utilizador
        if (pacman->n_moves == 0) {
            pthread_mutex_unlock(&trinco);
            
            command_t c;
            c.command = get_input();
            
            if (c.command == '\0') {
                pthread_mutex_lock(&trinco);
                if (!pacman->alive) {
                    game_result = DEAD_PACMAN;
                    game_running = 0;
                    pthread_mutex_unlock(&trinco);
                    break;
                }
                pthread_mutex_unlock(&trinco);
                
                sleep_ms(10);
                continue;
            }
            
            c.turns = 1;
            c.turns_left = 1;
            play = &c;
            
            pthread_mutex_lock(&trinco);
            
            if (!pacman->alive) {
                game_result = DEAD_PACMAN;
                game_running = 0;
                pthread_mutex_unlock(&trinco);
                break;
            }
            
            if (play->command == 'Q') {
                game_result = QUIT_GAME;
                game_running = 0;
                pthread_mutex_unlock(&trinco);
                break;
            }
            
            if (play->command == 'G') {
                if (backup_control == 0) {
                    game_result = CREATE_BACKUP;
                    game_running = 0;
                    pthread_mutex_unlock(&trinco);
                    break;
                }
                
            }
        } else {
            play = &pacman->moves[pacman->current_move % pacman->n_moves];
        }
        
        int result = move_pacman(board, args->pacman_index, play);
        
        if (result == REACHED_PORTAL) {
            game_result = NEXT_LEVEL;
            game_running = 0;
            pthread_mutex_unlock(&trinco);
            break;
        }
        
        if (result == DEAD_PACMAN) {
            game_result = DEAD_PACMAN;
            game_running = 0;
            pthread_mutex_unlock(&trinco);
            break;
        }
        
        pthread_mutex_unlock(&trinco);
        
        if (board->tempo > 0) {
            sleep_ms(board->tempo);
        } else {
            sleep_ms(10);
        }
    }
    
    return NULL;
}

void* ghost_thread_fn(void* arg) {
    ghost_thread_args_t* args = (ghost_thread_args_t*)arg;
    board_t* board = args->board;
    ghost_t* ghost = &board->ghosts[args->ghost_index];
    
    while (game_running) {
        pthread_mutex_lock(&trinco);
        
        if (!game_running) {
            pthread_mutex_unlock(&trinco);
            break;
        }
        
        command_t* cmd = &ghost->moves[ghost->current_move % ghost->n_moves];
        move_ghost(board, args->ghost_index, cmd);
        
        if (!board->pacmans[0].alive) {
            game_result = DEAD_PACMAN;
            game_running = 0;
            pthread_mutex_unlock(&trinco);
            break;
        }
        
        pthread_mutex_unlock(&trinco);
        
        if (board->tempo > 0) {
            sleep_ms(board->tempo);
        } else {
            sleep_ms(10);
        }
    }
    
    return NULL;
}

void* draw_thread_fn(void* arg) {
    draw_thread_args_t* args = (draw_thread_args_t*)arg;
    board_t* board = args->board;
    
    while (game_running) {
        pthread_mutex_lock(&trinco);
        draw_board(board, DRAW_MENU);
        pthread_mutex_unlock(&trinco);
        
        refresh_screen();
        
        if (board->tempo > 0) {
            sleep_ms(board->tempo);
        } else {
            sleep_ms(50);
        }
    }
    
    return NULL;
}

int play_board(board_t* game_board) {
    // Resetar flags globais
    game_running = 1;
    game_result = CONTINUE_PLAY;
    
    pthread_t pacman_tid;
    pthread_t ghost_tids[MAX_GHOSTS];
    pthread_t draw_tid;
    
    // Argumentos para as threads
    pacman_thread_args_t pacman_args = {
        .board = game_board,
        .pacman_index = 0
    };
    
    ghost_thread_args_t ghost_args[MAX_GHOSTS];
    for (int i = 0; i < game_board->n_ghosts; i++) {
        ghost_args[i].board = game_board;
        ghost_args[i].ghost_index = i;
    }
    
    draw_thread_args_t draw_args = {
        .board = game_board
    };
    
    // Criar thread do Pacman
    if (pthread_create(&pacman_tid, NULL, pacman_thread_fn, &pacman_args) != 0) {
        debug("Erro ao criar thread do Pacman\n");
        return QUIT_GAME;
    }
    
    // Criar threads dos monstros
    for (int i = 0; i < game_board->n_ghosts; i++) {
        if (pthread_create(&ghost_tids[i], NULL, ghost_thread_fn, &ghost_args[i]) != 0) {
            debug("Erro ao criar thread do monstro %d\n", i);
            game_running = 0;
            break;
        }
    }
    
    // Criar thread de desenho
    if (pthread_create(&draw_tid, NULL, draw_thread_fn, &draw_args) != 0) {
        debug("Erro ao criar thread de desenho\n");
        game_running = 0;
    }
    
    pthread_join(pacman_tid, NULL);
    
    for (int i = 0; i < game_board->n_ghosts; i++) {
        pthread_join(ghost_tids[i], NULL);
    }
    
    pthread_join(draw_tid, NULL);
    
    // Desenho final
    screen_refresh(game_board, DRAW_MENU);
    
    return game_result;
}

int main(int argc, char** argv) {

    if (argc != 2) {        //argc = numero de argumentos passados; se receber mais argumentos do que pacman e levels dá erro
        return 1;
    }

    const char *levels_dir = argv[1];       //guarda a diretoria dos levels em levels_dir
    srand((unsigned int)time(NULL));        //gerador de numeros aleatorios

    open_debug_file("debug.log");
    terminal_init();
    
    int accumulated_points = 0;
    bool end_game = false;
    board_t game_board;
    memset(&game_board, 0, sizeof(game_board));     //incializa a estrutura do board a 0
    DIR *directory = opendir(levels_dir);

    if (directory == NULL){
        return 1;
    }

    char caminho[1024];     //caminho ou buffer para guardar o path completo do level com espaço de 1024 para evitar overflow
    struct dirent *entry;
    int level_number = 1;

    while (!end_game && (entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        if (!strstr(entry->d_name, ".lvl"))         //se o ficheiro nao for .lvl 
            continue;

        snprintf(caminho, sizeof(caminho), "%s/%s", levels_dir, entry->d_name);     //cria o path completo do level

        parse_level_file_posix(caminho, levels_dir);
        parser_apply_to_board(&game_board);
        
        snprintf(game_board.level_name, sizeof(game_board.level_name), "Level %d", level_number);
        
        load_level(&game_board, accumulated_points);

        draw_board(&game_board, DRAW_MENU);
        refresh_screen();

        while (true) {
            int result = play_board(&game_board);

            if (result == CREATE_BACKUP) {
                backup_control = 1;
                backup_used = 0;
                
                while (true) {
                    pid_t pid = fork();
                    
                    if (pid < 0) {
                        debug("Erro no fork\n");
                        break;
                    }
                    
                    if (pid == 0) {
                        debug("[FILHO %d] Iniciando após checkpoint\n", getpid());
                        break;
                    }
                    else {
                        debug("[PAI %d] Esperando filho %d...\n", getpid(), pid);
                        int status;
                        waitpid(pid, &status, 0);
                        
                        if (WIFEXITED(status)) {
                            int exit_code = WEXITSTATUS(status);
                            debug("[PAI %d] Filho terminou com código %d\n", getpid(), exit_code);
                            
                            if (exit_code == 2) {
                                debug("[PAI %d] Terminando jogo (filho desistiu)\n", getpid());
                                screen_refresh(&game_board, DRAW_GAME_OVER);
                                sleep_ms(game_board.tempo);
                                accumulated_points = game_board.pacmans[0].points;
                                print_board(&game_board);
                                unload_level(&game_board);
                                end_game = true;
                                break;
                            }
                            
                            if (exit_code == 3) {
                                debug("[PAI %d] Filho venceu o jogo!\n", getpid());
                                screen_refresh(&game_board, DRAW_WIN);
                                sleep_ms(game_board.tempo);
                                accumulated_points = game_board.pacmans[0].points;
                                print_board(&game_board);
                                unload_level(&game_board);
                                end_game = true;
                                break;
                            }
                            
                            if (backup_used == 0) {
                                backup_used = 1;
                                debug("[PAI %d] Primeira morte - Restaurando checkpoint (backup_used agora = 1)\n", getpid());
                                draw_board(&game_board, DRAW_MENU);
                                refresh_screen();
                                backup_control = 0; 
                                break;
                            } else {
                                debug("[PAI %d] Segunda morte - Game Over (backup já foi usado)\n", getpid());
                                screen_refresh(&game_board, DRAW_GAME_OVER);
                                sleep_ms(game_board.tempo);
                                accumulated_points = game_board.pacmans[0].points;
                                print_board(&game_board);
                                unload_level(&game_board);
                                end_game = true;
                                break;
                            }
                        }
                    }
                }
                
                if (end_game) break;
                continue;
            }

            /* ======== JOGO SEM CHECKPOINT ======== */
            if (result == NEXT_LEVEL) {
            // if (backup_control == 1) {
            //     debug("[FILHO %d] Venceu o nível!\n", getpid());
            //     screen_refresh(&game_board, DRAW_WIN);
            //     sleep_ms(game_board.tempo);
            //     _exit(3);
            // }
            
            screen_refresh(&game_board, DRAW_WIN);
            sleep_ms(game_board.tempo);
            accumulated_points = game_board.pacmans[0].points;
            print_board(&game_board);
            unload_level(&game_board);
            level_number++;
            break;
        }

            if (result == DEAD_PACMAN) {
                if (backup_control == 1) {
                    debug("[FILHO %d] Morreu, voltando ao checkpoint\n", getpid());
                    screen_refresh(&game_board, DRAW_GAME_OVER);
                    sleep_ms(game_board.tempo);
                    _exit(0);
                }
                
                screen_refresh(&game_board, DRAW_GAME_OVER);
                sleep_ms(game_board.tempo);
                accumulated_points = game_board.pacmans[0].points;
                print_board(&game_board);
                unload_level(&game_board);
                end_game = true;
                break;
            }

            if (result == QUIT_GAME) {
                if (backup_control == 1) {
                    debug("[FILHO %d] Desistiu (Q)\n", getpid());
                    screen_refresh(&game_board, DRAW_GAME_OVER);
                    sleep_ms(game_board.tempo);
                    _exit(2);
                }
                
                screen_refresh(&game_board, DRAW_GAME_OVER);
                sleep_ms(game_board.tempo);
                accumulated_points = game_board.pacmans[0].points;
                print_board(&game_board);
                unload_level(&game_board);
                end_game = true;
                break;
            }

            accumulated_points = game_board.pacmans[0].points;
        }
    }
    
    if (backup_control == 1 && !end_game) {
        debug("[FILHO %d] Completou todos os níveis!\n", getpid());
        _exit(3);
    }
    
    closedir(directory);
    sleep_ms(1000);  // 1 segundo
    terminal_cleanup();
    close_debug_file();

    return 0;
}