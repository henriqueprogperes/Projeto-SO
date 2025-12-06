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

#define CONTINUE_PLAY 0
#define NEXT_LEVEL 1
#define QUIT_GAME 2
#define CREATE_BACKUP 4
#define MAX_SIZE_COMMAND 256

static int backup_control = 0;
static int backup_used = 0;  // Nova flag: 0 = backup não usado, 1 = já foi usado uma vez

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

    if (pacman->n_moves == 0) {
        command_t c; 
        c.command = get_input();

        if (c.command == '\0')
            return CONTINUE_PLAY;

        c.turns = 1;
        c.turns_left = 1;
        play = &c;
    }
    else {
        play = &pacman->moves[pacman->current_move % pacman->n_moves];
    }

    debug("KEY %c\n", play->command);

    if (play->command == 'Q') {
        return QUIT_GAME;
    }

    if (play->command == 'G') {
        debug("PLAY_BOARD: RECEBI TECLA G (backup_control=%d)\n", backup_control);
        if (backup_control == 0) {
            backup_control = 1;
            return CREATE_BACKUP;
        }
        debug("Backup já foi criado, não pode criar outro.\n");
        return CONTINUE_PLAY;
    }

    int result = move_pacman(game_board, 0, play);
    if (result == REACHED_PORTAL) {
        return NEXT_LEVEL;
    }

    if (result == DEAD_PACMAN) {
        return DEAD_PACMAN;
    }
    
    for (int i = 0; i < game_board->n_ghosts; i++) {
        ghost_t* ghost = &game_board->ghosts[i];
        move_ghost(game_board, i, &ghost->moves[ghost->current_move % ghost->n_moves]);
    }

    if (!game_board->pacmans[0].alive) {
        return DEAD_PACMAN;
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

    DIR *directory = opendir(levels_dir);
    if (directory == NULL){
        dprintf(STDOUT_FILENO, "Erro ao abrir a diretoria levels\n");
        return 1;
    }

    char caminho[1024];
    struct dirent *entry;
    int level_number = 1; // Adiciona contador de níveis

    while (!end_game && (entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        if (!strstr(entry->d_name, ".lvl"))
            continue;

        snprintf(caminho, sizeof(caminho), "%s/%s", levels_dir, entry->d_name);

        parse_level_file_posix(caminho, levels_dir);
        parser_apply_to_board(&game_board);
        
        // Define o nome do nível antes de load_level
        snprintf(game_board.level_name, sizeof(game_board.level_name), "Level %d", level_number);
        
        load_level(&game_board, accumulated_points);

        draw_board(&game_board, DRAW_MENU);
        refresh_screen();

        while (true) {
            int result = play_board(&game_board);

            /* ======== CRIAR CHECKPOINT (TECLA G) ======== */
            if (result == CREATE_BACKUP) {
                backup_control = 1;
                
                // Loop infinito: cria filho, espera morrer, cria novo
                while (true) {
                    pid_t pid = fork();
                    
                    if (pid < 0) {
                        debug("Erro no fork\n");
                        break;
                    }
                    
                    if (pid == 0) {
                        // ===== PROCESSO FILHO: joga níveis até morrer/vencer todos/desistir =====
                        debug("[FILHO %d] Iniciando após checkpoint\n", getpid());
                        
                        // Filho continua o loop principal de níveis
                        // (sai do bloco CREATE_BACKUP e volta ao loop normal)
                        break; // sai do while(true) do fork, volta ao loop do nível
                    }
                    else {
                        // ===== PROCESSO PAI: espera filho terminar =====
                        debug("[PAI %d] Esperando filho %d...\n", getpid(), pid);
                        int status;
                        waitpid(pid, &status, 0);
                        
                        if (WIFEXITED(status)) {
                            int exit_code = WEXITSTATUS(status);
                            debug("[PAI %d] Filho terminou com código %d\n", getpid(), exit_code);
                            
                            if (exit_code == 2) {
                                // Filho desistiu (Q) → terminar jogo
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
                                // Filho venceu TODOS os níveis (último portal)
                                debug("[PAI %d] Filho venceu o jogo!\n", getpid());
                                screen_refresh(&game_board, DRAW_WIN);
                                sleep_ms(game_board.tempo);
                                accumulated_points = game_board.pacmans[0].points;
                                print_board(&game_board);
                                unload_level(&game_board);
                                end_game = true;
                                break;
                            }
                            
                            // exit_code == 0: morreu
                            if (backup_used == 0) {
                                // Primeira morte: restaurar checkpoint
                                backup_used = 1;  // Marca que o backup já foi usado
                                debug("[PAI %d] Primeira morte - Restaurando checkpoint (backup_used agora = 1)\n", getpid());
                                draw_board(&game_board, DRAW_MENU);
                                refresh_screen();
                                // Volta ao início do while(true) → cria novo filho
                            } else {
                                // Segunda morte: game over definitivo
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
                
                // Se somos o filho, continua o jogo normalmente
                // Se somos o pai e end_game=true, sai
                if (end_game) break;
                continue;
            }

            /* ======== JOGO SEM CHECKPOINT ======== */
            if (result == NEXT_LEVEL) {
                screen_refresh(&game_board, DRAW_WIN);
                sleep_ms(game_board.tempo);
                accumulated_points = game_board.pacmans[0].points;
                print_board(&game_board);
                unload_level(&game_board);
                level_number++; // Incrementa o número do nível
                break; // próximo nível
            }

            if (result == DEAD_PACMAN) {
                if (backup_control == 1) {
                    // Estamos no filho e morremos → voltar ao checkpoint
                    debug("[FILHO %d] Morreu, voltando ao checkpoint\n", getpid());
                    screen_refresh(&game_board, DRAW_GAME_OVER);
                    sleep_ms(game_board.tempo);
                    _exit(0); // código 0 = morreu
                }
                
                // Sem backup ativo → game over definitivo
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
                    // Filho desistiu
                    debug("[FILHO %d] Desistiu (Q)\n", getpid());
                    screen_refresh(&game_board, DRAW_GAME_OVER);
                    sleep_ms(game_board.tempo);
                    _exit(2); // código 2 = desistiu
                }
                
                // Sem backup → sair normalmente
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
    }
    
    // Quando sai do loop: não há mais níveis
    if (backup_control == 1 && !end_game) {
        // Filho completou todos os níveis
        debug("[FILHO %d] Completou todos os níveis!\n", getpid());
        _exit(3); // código 3 = venceu o jogo
    }

    closedir(directory);
    terminal_cleanup();
    close_debug_file();

    return 0;
}