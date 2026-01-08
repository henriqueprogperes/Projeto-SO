// game.c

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
#include <pthread.h>
#include <errno.h>
#include <stdbool.h>
#include "protocol.h"

#define CONTINUE_PLAY 0
#define NEXT_LEVEL 1
#define QUIT_GAME 2
#define CREATE_BACKUP 4
#define MAX_SIZE_COMMAND 256

// Sincronização entre threads
pthread_mutex_t trinco = PTHREAD_MUTEX_INITIALIZER;
static int game_running = 1;
static int game_result = CONTINUE_PLAY;

static void parse_level_file_posix(const char *path, const char *levels_dir) {

    int fd = open(path, O_RDONLY);      // abre o ficheiro em Read Only

    if (fd < 0) return;

    char buf[4096];
    char line[MAX_SIZE_COMMAND];
    size_t line_len = 0;        // guarda o tamanho da linha lida

    ssize_t nread;              // número de bytes lidos
    parser_reset();

    while ((nread = read(fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < nread; i++) {
            char c = buf[i];
            if (c == '\r') continue;
            if (c == '\n') {        // nova linha -> termina a string e chama o parser
                line[line_len] = '\0';
                parse_line(line, levels_dir);
                line_len = 0;
            } else {                // adiciona o caracter ao buffer da linha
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


typedef struct {
    board_t* board;
    int pacman_index;
    int fd_pedidos;
} pacman_thread_args_t;

typedef struct {
    board_t* board;
    int ghost_index;
} ghost_thread_args_t;

typedef struct {
    board_t* board;
    int fd_notif;          // FIFO de notificações do cliente
    int* game_running_ptr; // ponteiro para a flag global
} session_manager_args_t;

typedef struct {
    board_t board;
    int fd_pedidos;
    int fd_notif;
    int accumulated_points;
} Session;


/* Versão simples usando apenas read() para detetar EOF.
   Quando o cliente fecha o FIFO, a próxima read() devolve 0 (EOF)
   e tratamos isso como desconexão. */
void* pacman_thread_fn(void* arg) {
    pacman_thread_args_t* args = (pacman_thread_args_t*)arg;
    board_t* board = args->board;
    pacman_t* pacman = &board->pacmans[args->pacman_index];
    int fd_pedidos = args->fd_pedidos;

    printf("DEBUG: Pacman thread iniciada. n_moves=%d\n", pacman->n_moves);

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

        if (pacman->n_moves == 0) {
            pthread_mutex_unlock(&trinco);

            // Ler primeiro o op_code (bloqueante)
            char op;
            ssize_t n = read(fd_pedidos, &op, 1);

            // Cliente fechou FIFO (EOF)
            if (n == 0) {
                pthread_mutex_lock(&trinco);
                game_result = QUIT_GAME;
                game_running = 0;
                pthread_mutex_unlock(&trinco);
                break;
            }

            // Erro temporário
            if (n < 0) {
                sleep_ms(10);
                continue;
            }

            // Tratar disconnect imediato
            if (op == OP_CODE_DISCONNECT) {
                pthread_mutex_lock(&trinco);
                game_result = QUIT_GAME;
                game_running = 0;
                pthread_mutex_unlock(&trinco);
                break;
            }

            // Esperamos um OP_CODE_PLAY
            if (op != OP_CODE_PLAY) {
                // comando desconhecido, ignorar e continuar
                sleep_ms(10);
                continue;
            }

            // ler o resto da mensagem PLAY (neste protocolo só há um char command)
            play_msg_t msg;
            msg.op_code = op;
            ssize_t r = read(fd_pedidos, &msg.command, sizeof(msg.command));
            if (r <= 0) {
                // erro a ler comando, tentar novamente
                sleep_ms(10);
                continue;
            }

            // Construir comando
            command_t c;
            c.command = msg.command;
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

        } else {
            // Pacman automático

            // 1) respeitar PASSO (espera inicial)
            if (pacman->waiting > 0) {
                pacman->waiting--;
                pthread_mutex_unlock(&trinco);

                if (board->tempo > 0) sleep_ms(board->tempo);
                else sleep_ms(10);

                continue;
            }

            // 2) escolher comando e garantir turns_left inicializado
            play = &pacman->moves[pacman->current_move % pacman->n_moves];
            if (play->turns_left <= 0) {
                play->turns_left = (play->turns > 0) ? play->turns : 1;
            }

            fprintf(stderr, "DEBUG: automatic move index=%d total=%d cmd='%c'\n",
                    pacman->current_move, pacman->n_moves, play->command);

            pacman->current_move++;
        }

        // Executar movimento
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

        if (board->tempo > 0)
            sleep_ms(board->tempo);
        else
            sleep_ms(10);
    }

    return NULL;
}

// Thread que controla o movimento dos fantasmas
void* ghost_thread_fn(void* arg) {
    ghost_thread_args_t* args = (ghost_thread_args_t*)arg;
    board_t* board = args->board;
    ghost_t* ghost = &board->ghosts[args->ghost_index];
    
    while (game_running) {
        // Região crítica - protegida por mutex
        pthread_mutex_lock(&trinco);
        
        if (!game_running) {
            pthread_mutex_unlock(&trinco);
            break;
        }
        
        // Executa movimento do fantasma
        command_t* cmd = &ghost->moves[ghost->current_move % ghost->n_moves];
        move_ghost(board, args->ghost_index, cmd);
        
        // Verifica se Pacman morreu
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


void* session_manager_thread_fn(void* arg) {
    session_manager_args_t* args = (session_manager_args_t*)arg;
    board_t* board = args->board;
    int fd_notif = args->fd_notif;

    while (*(args->game_running_ptr)) {

        pthread_mutex_lock(&trinco);

        // Construir header da mensagem
        update_header_t h;
        h.op_code = OP_CODE_BOARD;
        h.width = board->width;
        h.height = board->height;
        h.tempo = board->tempo;
        h.victory = (game_result == NEXT_LEVEL);
        h.game_over = (game_result == DEAD_PACMAN || game_result == QUIT_GAME);
        h.accumulated_points = board->pacmans[0].points;

        // Enviar header
        if (write(fd_notif, &h, sizeof(h)) <= 0) {
            // Cliente fechou FIFO → terminar sessão
            game_running = 0;
            pthread_mutex_unlock(&trinco);
            break;
        }

        // Enviar conteúdo do tabuleiro
        int total = board->width * board->height;
        char* buf = malloc(total);
        if (!buf) {
            // falha de memória (muito improvável em testes), terminar
            game_running = 0;
            pthread_mutex_unlock(&trinco);
            break;
        }

        for (int i = 0; i < total; i++) {
            buf[i] = board->board[i].content;
        }

        if (write(fd_notif, buf, total) <= 0) {
            // Cliente fechou FIFO → terminar sessão
            game_running = 0;
            free(buf);
            pthread_mutex_unlock(&trinco);
            break;
        }
        free(buf);

        pthread_mutex_unlock(&trinco);

        // Esperar pelo próximo ciclo
        if (board->tempo > 0)
            sleep_ms(board->tempo);
        else
            sleep_ms(100);
    }

    return NULL;
}




int play_board_server(Session *s) {
    board_t *game_board = &s->board;

    game_running = 1;
    game_result = CONTINUE_PLAY;

    pthread_t pacman_tid;
    pthread_t ghost_tids[MAX_GHOSTS];
    pthread_t session_tid;
    int created_ghosts = 0;
    int session_created = 0;

    pacman_thread_args_t pacman_args = {
        .board = game_board,
        .pacman_index = 0,
        .fd_pedidos = s->fd_pedidos
    };

    if (pthread_create(&pacman_tid, NULL, pacman_thread_fn, &pacman_args) != 0) {
        fprintf(stderr, "Erro ao criar thread do Pacman\n");
        game_running = 0;
        return QUIT_GAME;
    }

    ghost_thread_args_t ghost_args[MAX_GHOSTS];

    for (int i = 0; i < game_board->n_ghosts; i++) {
        ghost_args[i].board = game_board;
        ghost_args[i].ghost_index = i;

        if (pthread_create(&ghost_tids[i], NULL, ghost_thread_fn, &ghost_args[i]) != 0) {
            fprintf(stderr, "Erro ao criar thread do fantasma %d\n", i);
            game_running = 0;
            break;
        }
        created_ghosts++;
    }
    
    session_manager_args_t session_args = {
        .board = game_board,
        .fd_notif = s->fd_notif,
        .game_running_ptr = &game_running
    };

    if (pthread_create(&session_tid, NULL, session_manager_thread_fn, &session_args) != 0) {
        fprintf(stderr, "Erro ao criar thread gestora da sessão\n");
        game_running = 0;
    } else {
        session_created = 1;
    }

    pthread_join(pacman_tid, NULL);

    for (int i = 0; i < created_ghosts; i++) {
        pthread_join(ghost_tids[i], NULL);
    }

    if (session_created) {
        pthread_join(session_tid, NULL);
    }

    return game_result;
}

int main(int argc, char** argv) {

    if (argc != 4) {   // agora recebe levels_dir, max_games, fifo_registo
        return 1;
    }

    const char *levels_dir = argv[1];
    const char *fifo_registo = argv[3];

    srand((unsigned int)time(NULL));

    open_debug_file("debug.log");

    printf("Servidor: a criar FIFO de registo %s\n", fifo_registo);

    // criar fifo de registo (ignorar EEXIST)
    if (mkfifo(fifo_registo, 0666) < 0) {
        if (errno != EEXIST) {
            perror("Erro ao criar FIFO de registo");
            return 1;
        }
    }

    printf("Servidor: a abrir FIFO de registo para leitura...\n");

    int fd_registo = open(fifo_registo, O_RDONLY);
    if (fd_registo < 0) {
        perror("Erro ao abrir FIFO de registo");
        return 1;
    }

    printf("Servidor: FIFO de registo aberto, a aguardar cliente...\n");

    // esperar pedido de conexão
    connect_msg_t conn;
    int n = read(fd_registo, &conn, sizeof(conn));
    close(fd_registo);

    if (n != sizeof(conn)) {
        printf("Servidor: erro ao ler mensagem de conexão (lidos %d bytes)\n", n);
        return 1;
    }

    printf("Servidor: pedido de conexão recebido\n");
    printf("  req_pipe: %s\n", conn.req_pipe);
    printf("  notif_pipe: %s\n", conn.notif_pipe);

    // validar op_code mínimo (inputs perfeitos, mas fazemos esta checagem simples)
    if (conn.op_code != OP_CODE_CONNECT) {
        printf("Servidor: op_code inválido: %d\n", conn.op_code);
        return 1;
    }

    // abrir fifos do cliente NA ORDEM CORRETA
    printf("Servidor: a abrir req_pipe...\n");
    int fd_pedidos = open(conn.req_pipe, O_RDONLY);
    if (fd_pedidos < 0) {
        perror("Erro ao abrir req_pipe");
        return 1;
    }

    printf("Servidor: req_pipe aberto, a abrir notif_pipe...\n");
    int fd_notif   = open(conn.notif_pipe, O_WRONLY);
    if (fd_notif < 0) {
        perror("Erro ao abrir notif_pipe");
        close(fd_pedidos);
        return 1;
    }

    printf("Servidor: FIFOs abertos com sucesso\n");

    // enviar resposta ao cliente
    connect_reply_t reply;
    reply.op_code = OP_CODE_CONNECT;
    reply.result = 0;
    if (write(fd_notif, &reply, sizeof(reply)) != (ssize_t)sizeof(reply)) {
        // cliente fechou ou erro -> terminar
        close(fd_pedidos);
        close(fd_notif);
        return 1;
    }

    printf("Servidor: resposta enviada ao cliente\n");

    // sessão
    Session s;
    memset(&s, 0, sizeof(s));
    s.fd_pedidos = fd_pedidos;
    s.fd_notif = fd_notif;

    int accumulated_points = 0;
    bool end_game = false;

    DIR *directory = opendir(levels_dir);
    if (directory == NULL) {
        close(fd_pedidos);
        close(fd_notif);
        return 1;
    }

    char caminho[1024];
    struct dirent *entry;
    int level_number = 1;

    // igual ao teu código original, mas sem ncurses
    while (!end_game && (entry = readdir(directory)) != NULL) {

        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        if (!strstr(entry->d_name, ".lvl"))
            continue;

        if (level_number > MAX_LEVELS)
            break;

        snprintf(caminho, sizeof(caminho), "%s/%s", levels_dir, entry->d_name);

        // carregar nível
        parse_level_file_posix(caminho, levels_dir);
        parser_apply_to_board(&s.board);

        snprintf(s.board.level_name, sizeof(s.board.level_name), "Level %d", level_number);

        load_level(&s.board, accumulated_points);
        fprintf(stderr, "DEBUG: after load_level: pacman[0].n_moves=%d alive=%d\n", s.board.pacmans[0].n_moves, s.board.pacmans[0].alive);

        // Enviar tabuleiro inicial ao cliente
        {
            update_header_t h;
            h.op_code = OP_CODE_BOARD;
            h.width = s.board.width;
            h.height = s.board.height;
            h.tempo = s.board.tempo;
            h.victory = 0;
            h.game_over = 0;
            h.accumulated_points = s.board.pacmans[0].points;

            if (write(s.fd_notif, &h, sizeof(h)) != (ssize_t)sizeof(h)) {
                // cliente fechou -> terminar sessão
                unload_level(&s.board);
                end_game = true;
                break;
            }

            int total = s.board.width * s.board.height;
            char *buf = malloc(total);
            if (!buf) {
                unload_level(&s.board);
                end_game = true;
                break;
            }

            for (int i = 0; i < total; i++) {
                buf[i] = s.board.board[i].content;
            }

            if (write(s.fd_notif, buf, total) != (ssize_t)total) {
                free(buf);
                unload_level(&s.board);
                end_game = true;
                break;
            }
            free(buf);
        }

        // jogar nível (versão servidor)
        int result = play_board_server(&s);

        // atualizar pontos
        accumulated_points = s.board.pacmans[0].points;

        // Enviar estado final do nível ao cliente (mantendo o protocolo)
        {
            update_header_t h;
            h.op_code = OP_CODE_BOARD;
            h.width = s.board.width;
            h.height = s.board.height;
            h.tempo = s.board.tempo;
            h.victory = (result == NEXT_LEVEL) ? 1 : 0;
            h.game_over = (result == DEAD_PACMAN || result == QUIT_GAME) ? 1 : 0;
            h.accumulated_points = accumulated_points;

            // header
            if (write(s.fd_notif, &h, sizeof(h)) != (ssize_t)sizeof(h)) {
                // cliente fechou -> terminar
                unload_level(&s.board);
                end_game = true;
                break;
            }

            // board
            int total = s.board.width * s.board.height;
            char *buf = malloc(total);
            if (!buf) {
                unload_level(&s.board);
                end_game = true;
                break;
            }
            for (int i = 0; i < total; i++) buf[i] = s.board.board[i].content;

            if (write(s.fd_notif, buf, total) != (ssize_t)total) {
                free(buf);
                unload_level(&s.board);
                end_game = true;
                break;
            }
            free(buf);
        }

        unload_level(&s.board);

        if (result == NEXT_LEVEL) {
            level_number++;
            continue;
        }

        if (result == DEAD_PACMAN || result == QUIT_GAME) {
            end_game = true;
            break;
        }
    }

    closedir(directory);

    // Se terminou porque acabaram os níveis (e não por morte/quit), notificar fim do jogo
    if (!end_game) {
        update_header_t h;
        h.op_code = OP_CODE_BOARD;
        h.width = 0;
        h.height = 0;
        h.tempo = 0;
        h.victory = 1;      // vitória global (acabou níveis)
        h.game_over = 1;    // terminar cliente
        h.accumulated_points = accumulated_points;

        (void)write(fd_notif, &h, sizeof(h));
        // sem tabuleiro (width*height == 0)
    }

    close(fd_pedidos);
    close(fd_notif);

    close_debug_file();
    unlink(fifo_registo);

    return 0;
}
