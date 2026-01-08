// game.c - Servidor PacmanIST com suporte a múltiplas sessões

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
#include <semaphore.h>
#include <errno.h>
#include <stdbool.h>
#include "protocol.h"

#define CONTINUE_PLAY 0
#define NEXT_LEVEL 1
#define QUIT_GAME 2
#define CREATE_BACKUP 4
#define MAX_SIZE_COMMAND 256
#define MAX_GAMES 5

// ============================================================================
// BUFFER PRODUTOR-CONSUMIDOR
// ============================================================================

typedef struct {
    connect_msg_t queue[MAX_GAMES];
    int in;
    int out;
    int count;
    pthread_mutex_t mutex;
    sem_t empty;
    sem_t full;
} request_buffer_t;

static request_buffer_t request_buffer;

void buffer_init(int max_games) {
    request_buffer.in = 0;
    request_buffer.out = 0;
    request_buffer.count = 0;
    pthread_mutex_init(&request_buffer.mutex, NULL);
    sem_init(&request_buffer.empty, 0, max_games);
    sem_init(&request_buffer.full, 0, 0);
}

void buffer_insert(connect_msg_t msg) {
    sem_wait(&request_buffer.empty);
    
    pthread_mutex_lock(&request_buffer.mutex);
    request_buffer.queue[request_buffer.in] = msg;
    request_buffer.in = (request_buffer.in + 1) % MAX_GAMES;
    request_buffer.count++;
    pthread_mutex_unlock(&request_buffer.mutex);
    
    sem_post(&request_buffer.full);
}

connect_msg_t buffer_remove() {
    sem_wait(&request_buffer.full);
    
    pthread_mutex_lock(&request_buffer.mutex);
    connect_msg_t msg = request_buffer.queue[request_buffer.out];
    request_buffer.out = (request_buffer.out + 1) % MAX_GAMES;
    request_buffer.count--;
    pthread_mutex_unlock(&request_buffer.mutex);
    
    sem_post(&request_buffer.empty);
    
    return msg;
}

// ============================================================================
// VARIÁVEIS GLOBAIS
// ============================================================================

static const char *g_levels_dir = NULL;

// ============================================================================
// ESTRUTURA DE SESSÃO (agora com suas próprias variáveis de controlo)
// ============================================================================

typedef struct {
    board_t board;
    int fd_pedidos;
    int fd_notif;
    int accumulated_points;
    
    // NOVO: cada sessão tem suas próprias variáveis
    pthread_mutex_t trinco;
    int game_running;
    int game_result;
} Session;

// ============================================================================
// FUNÇÕES ORIGINAIS (COM PEQUENAS ALTERAÇÕES)
// ============================================================================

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
    Session* session;  // NOVO: ponteiro para a sessão
} pacman_thread_args_t;

typedef struct {
    board_t* board;
    int ghost_index;
    Session* session;  // NOVO: ponteiro para a sessão
} ghost_thread_args_t;

typedef struct {
    board_t* board;
    int fd_notif;
    int* game_running_ptr;
    Session* session;  // NOVO: ponteiro para a sessão
} session_manager_args_t;

void* pacman_thread_fn(void* arg) {
    pacman_thread_args_t* args = (pacman_thread_args_t*)arg;
    board_t* board = args->board;
    pacman_t* pacman = &board->pacmans[args->pacman_index];
    int fd_pedidos = args->fd_pedidos;
    Session* s = args->session;  // NOVO: usar a sessão

    while (s->game_running) {  // MUDOU: usar s->game_running
        command_t* play;

        pthread_mutex_lock(&s->trinco);  // MUDOU: usar s->trinco

        if (!s->game_running) {  // MUDOU
            pthread_mutex_unlock(&s->trinco);  // MUDOU
            break;
        }

        if (!pacman->alive) {
            s->game_result = DEAD_PACMAN;  // MUDOU
            s->game_running = 0;  // MUDOU
            pthread_mutex_unlock(&s->trinco);  // MUDOU
            break;
        }

        if (pacman->n_moves == 0) {
            pthread_mutex_unlock(&s->trinco);  // MUDOU

            char op;
            ssize_t n = read(fd_pedidos, &op, 1);

            if (n == 0) {
                pthread_mutex_lock(&s->trinco);  // MUDOU
                s->game_result = QUIT_GAME;  // MUDOU
                s->game_running = 0;  // MUDOU
                pthread_mutex_unlock(&s->trinco);  // MUDOU
                break;
            }

            if (n < 0) {
                sleep_ms(10);
                continue;
            }

            if (op == OP_CODE_DISCONNECT) {
                pthread_mutex_lock(&s->trinco);  // MUDOU
                s->game_result = QUIT_GAME;  // MUDOU
                s->game_running = 0;  // MUDOU
                pthread_mutex_unlock(&s->trinco);  // MUDOU
                break;
            }

            if (op != OP_CODE_PLAY) {
                sleep_ms(10);
                continue;
            }

            play_msg_t msg;
            msg.op_code = op;
            ssize_t r = read(fd_pedidos, &msg.command, sizeof(msg.command));
            if (r <= 0) {
                sleep_ms(10);
                continue;
            }

            command_t c;
            c.command = msg.command;
            c.turns = 1;
            c.turns_left = 1;
            play = &c;

            pthread_mutex_lock(&s->trinco);  // MUDOU

            if (!pacman->alive) {
                s->game_result = DEAD_PACMAN;  // MUDOU
                s->game_running = 0;  // MUDOU
                pthread_mutex_unlock(&s->trinco);  // MUDOU
                break;
            }

            if (play->command == 'Q') {
                s->game_result = QUIT_GAME;  // MUDOU
                s->game_running = 0;  // MUDOU
                pthread_mutex_unlock(&s->trinco);  // MUDOU
                break;
            }

        } else {
            if (pacman->waiting > 0) {
                pacman->waiting--;
                pthread_mutex_unlock(&s->trinco);  // MUDOU

                if (board->tempo > 0) sleep_ms(board->tempo);
                else sleep_ms(10);

                continue;
            }

            play = &pacman->moves[pacman->current_move % pacman->n_moves];
            if (play->turns_left <= 0) {
                play->turns_left = (play->turns > 0) ? play->turns : 1;
            }

            pacman->current_move++;
        }

        int result = move_pacman(board, args->pacman_index, play);

        if (result == REACHED_PORTAL) {
            s->game_result = NEXT_LEVEL;  // MUDOU
            s->game_running = 0;  // MUDOU
            pthread_mutex_unlock(&s->trinco);  // MUDOU
            break;
        }

        if (result == DEAD_PACMAN) {
            s->game_result = DEAD_PACMAN;  // MUDOU
            s->game_running = 0;  // MUDOU
            pthread_mutex_unlock(&s->trinco);  // MUDOU
            break;
        }

        pthread_mutex_unlock(&s->trinco);  // MUDOU

        if (board->tempo > 0)
            sleep_ms(board->tempo);
        else
            sleep_ms(10);
    }

    return NULL;
}

void* ghost_thread_fn(void* arg) {
    ghost_thread_args_t* args = (ghost_thread_args_t*)arg;
    board_t* board = args->board;
    ghost_t* ghost = &board->ghosts[args->ghost_index];
    Session* s = args->session;  // NOVO
    
    while (s->game_running) {  // MUDOU
        pthread_mutex_lock(&s->trinco);  // MUDOU
        
        if (!s->game_running) {  // MUDOU
            pthread_mutex_unlock(&s->trinco);  // MUDOU
            break;
        }
        
        command_t* cmd = &ghost->moves[ghost->current_move % ghost->n_moves];
        move_ghost(board, args->ghost_index, cmd);
        
        if (!board->pacmans[0].alive) {
            s->game_result = DEAD_PACMAN;  // MUDOU
            s->game_running = 0;  // MUDOU
            pthread_mutex_unlock(&s->trinco);  // MUDOU
            break;
        }
        
        pthread_mutex_unlock(&s->trinco);  // MUDOU
        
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
    Session* s = args->session;  // NOVO

    while (*(args->game_running_ptr)) {

        pthread_mutex_lock(&s->trinco);  // MUDOU

        update_header_t h;
        h.op_code = OP_CODE_BOARD;
        h.width = board->width;
        h.height = board->height;
        h.tempo = board->tempo;
        h.victory = (s->game_result == NEXT_LEVEL);  // MUDOU
        h.game_over = (s->game_result == DEAD_PACMAN || s->game_result == QUIT_GAME);  // MUDOU
        h.accumulated_points = board->pacmans[0].points;

        if (write(fd_notif, &h, sizeof(h)) <= 0) {
            s->game_running = 0;  // MUDOU
            pthread_mutex_unlock(&s->trinco);  // MUDOU
            break;
        }

        int total = board->width * board->height;
        char* buf = malloc(total);
        if (!buf) {
            s->game_running = 0;  // MUDOU
            pthread_mutex_unlock(&s->trinco);  // MUDOU
            break;
        }

        for (int i = 0; i < total; i++) {
            buf[i] = board->board[i].content;
        }

        if (write(fd_notif, buf, total) <= 0) {
            s->game_running = 0;  // MUDOU
            free(buf);
            pthread_mutex_unlock(&s->trinco);  // MUDOU
            break;
        }
        free(buf);

        pthread_mutex_unlock(&s->trinco);  // MUDOU

        if (board->tempo > 0)
            sleep_ms(board->tempo);
        else
            sleep_ms(100);
    }

    return NULL;
}

int play_board_server(Session *s) {
    board_t *game_board = &s->board;

    s->game_running = 1;  // MUDOU: inicializar na sessão
    s->game_result = CONTINUE_PLAY;  // MUDOU: inicializar na sessão

    pthread_t pacman_tid;
    pthread_t ghost_tids[MAX_GHOSTS];
    pthread_t session_tid;
    int created_ghosts = 0;
    int session_created = 0;

    pacman_thread_args_t pacman_args = {
        .board = game_board,
        .pacman_index = 0,
        .fd_pedidos = s->fd_pedidos,
        .session = s  // NOVO
    };

    if (pthread_create(&pacman_tid, NULL, pacman_thread_fn, &pacman_args) != 0) {
        s->game_running = 0;  // MUDOU
        return QUIT_GAME;
    }

    ghost_thread_args_t ghost_args[MAX_GHOSTS];

    for (int i = 0; i < game_board->n_ghosts; i++) {
        ghost_args[i].board = game_board;
        ghost_args[i].ghost_index = i;
        ghost_args[i].session = s;  // NOVO

        if (pthread_create(&ghost_tids[i], NULL, ghost_thread_fn, &ghost_args[i]) != 0) {
            s->game_running = 0;  // MUDOU
            break;
        }
        created_ghosts++;
    }
    
    session_manager_args_t session_args = {
        .board = game_board,
        .fd_notif = s->fd_notif,
        .game_running_ptr = &s->game_running,  // MUDOU
        .session = s  // NOVO
    };

    if (pthread_create(&session_tid, NULL, session_manager_thread_fn, &session_args) != 0) {
        s->game_running = 0;  // MUDOU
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

    return s->game_result;  // MUDOU
}

// ============================================================================
// FUNÇÃO QUE TRATA UMA SESSÃO COMPLETA
// ============================================================================

void run_single_session(connect_msg_t msg) {
   
    int fd_pedidos = open(msg.req_pipe, O_RDONLY);
    if (fd_pedidos < 0) {
        perror("Erro ao abrir req_pipe");
        return;
    }

    int fd_notif = open(msg.notif_pipe, O_WRONLY);
    if (fd_notif < 0) {
        perror("Erro ao abrir notif_pipe");
        close(fd_pedidos);
        return;
    }

    connect_reply_t reply;
    reply.op_code = OP_CODE_CONNECT;
    reply.result = 0;
    if (write(fd_notif, &reply, sizeof(reply)) != (ssize_t)sizeof(reply)) {
        close(fd_pedidos);
        close(fd_notif);
        return;
    }

    Session s;
    memset(&s, 0, sizeof(s));
    s.fd_pedidos = fd_pedidos;
    s.fd_notif = fd_notif;
    pthread_mutex_init(&s.trinco, NULL);  // NOVO: inicializar mutex da sessão

    int accumulated_points = 0;
    bool end_game = false;

    DIR *directory = opendir(g_levels_dir);
    if (directory == NULL) {
        close(fd_pedidos);
        close(fd_notif);
        pthread_mutex_destroy(&s.trinco);  // NOVO
        return;
    }

    char caminho[1024];
    struct dirent *entry;
    int level_number = 1;

    while (!end_game && (entry = readdir(directory)) != NULL) {

        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        if (!strstr(entry->d_name, ".lvl"))
            continue;

        if (level_number > MAX_LEVELS)
            break;

        snprintf(caminho, sizeof(caminho), "%s/%s", g_levels_dir, entry->d_name);

        parse_level_file_posix(caminho, g_levels_dir);
        parser_apply_to_board(&s.board);

        snprintf(s.board.level_name, sizeof(s.board.level_name), "Level %d", level_number);

        load_level(&s.board, accumulated_points);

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

        int result = play_board_server(&s);

        accumulated_points = s.board.pacmans[0].points;

        {
            update_header_t h;
            h.op_code = OP_CODE_BOARD;
            h.width = s.board.width;
            h.height = s.board.height;
            h.tempo = s.board.tempo;
            h.victory = (result == NEXT_LEVEL) ? 1 : 0;
            h.game_over = (result == DEAD_PACMAN || result == QUIT_GAME) ? 1 : 0;
            h.accumulated_points = accumulated_points;

            if (write(s.fd_notif, &h, sizeof(h)) != (ssize_t)sizeof(h)) {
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
            sleep_ms(500);
            end_game = true;
            break;
        }
    }

    closedir(directory);

    if (!end_game) {
        update_header_t h;
        h.op_code = OP_CODE_BOARD;
        h.width = 0;
        h.height = 0;
        h.tempo = 0;
        h.victory = 1;
        h.game_over = 1;
        h.accumulated_points = accumulated_points;

        (void)write(fd_notif, &h, sizeof(h));
    }
    sleep_ms(300); 
    close(fd_pedidos);
    close(fd_notif);
    pthread_mutex_destroy(&s.trinco);  // NOVO: destruir mutex

}

// ============================================================================
// THREAD ANFITRIÃ
// ============================================================================

void* host_thread(void* arg) {
    const char *fifo_registo = (const char*)arg;
    
    while (1) {
        int fd_registo = open(fifo_registo, O_RDONLY);
        if (fd_registo < 0) {
            perror("Erro ao abrir FIFO de registo");
            sleep(1);
            continue;
        }
        
        connect_msg_t msg;
        ssize_t n = read(fd_registo, &msg, sizeof(msg));
        
        if (n == sizeof(msg) && msg.op_code == OP_CODE_CONNECT) {
            buffer_insert(msg);
        }
        
        close(fd_registo);
    }
    
    return NULL;
}

// ============================================================================
// THREAD GESTORA DE SESSÃO
// ============================================================================

void* session_thread_fn(void* arg) {
    (void)arg;
    
    while (1) {
        connect_msg_t msg = buffer_remove();
        
        run_single_session(msg);
    }
    
    return NULL;
}

// ============================================================================
// MAIN
// ============================================================================

int main(int argc, char** argv) {
    if (argc != 4) {
        return 1;
    }

    g_levels_dir = argv[1];
    int max_games = atoi(argv[2]);
    const char *fifo_registo = argv[3];

    if (max_games <= 0 || max_games > MAX_GAMES) {
        return 1;
    }

    srand((unsigned int)time(NULL));
    open_debug_file("debug.log");

    unlink(fifo_registo);
    if (mkfifo(fifo_registo, 0666) < 0) {
        if (errno != EEXIST) {
            perror("Erro ao criar FIFO de registo");
            return 1;
        }
    }

    buffer_init(max_games);

    pthread_t host_tid;
    if (pthread_create(&host_tid, NULL, host_thread, (void*)fifo_registo) != 0) {
        perror("Erro ao criar thread anfitriã");
        return 1;
    }

    pthread_t session_tids[MAX_GAMES];
    for (int i = 0; i < max_games; i++) {
        if (pthread_create(&session_tids[i], NULL, session_thread_fn, NULL) != 0) {
            perror("Erro ao criar thread gestora");
            return 1;
        }
    }

    pthread_join(host_tid, NULL);
    for (int i = 0; i < max_games; i++) {
        pthread_join(session_tids[i], NULL);
    }

    close_debug_file();
    unlink(fifo_registo);

    return 0;
}