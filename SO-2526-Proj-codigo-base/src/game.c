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
#include <signal.h>
#include "protocol.h"
#include <ctype.h>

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
    int in;                             //O proximo cliente a ser inserido na fila de connect fica nesta posição, in = (in + 1) % MAX_GAMES
    int out;                            //O proximo cliente a ser removido da fila de connect fica nesta posição, ou seja o próximo a ser atendido
    int count;                         //Número de clientes na fila
    pthread_mutex_t mutex;
    sem_t empty;                           //Número de lugares vazios na fila
    sem_t full;                            //Numero de lugares ocupados na fila
} request_buffer_t;

static request_buffer_t request_buffer;


void buffer_insert(connect_msg_t msg) {
    sem_wait(&request_buffer.empty);        //Espera até haver espaço livre na fila
    
    pthread_mutex_lock(&request_buffer.mutex);
    request_buffer.queue[request_buffer.in] = msg;      //Coloca o pedido na posição da fila
    request_buffer.in = (request_buffer.in + 1) % MAX_GAMES;    //Incrementa o índice circular
    request_buffer.count++;
    pthread_mutex_unlock(&request_buffer.mutex);
    
    sem_post(&request_buffer.full);             //Acorda uma thread de sessão que esteja à espera de pedidos
}

connect_msg_t buffer_remove() {
    sem_wait(&request_buffer.full);      //Acorda quando existir um cliente que se quer ligar
    
    pthread_mutex_lock(&request_buffer.mutex);
    connect_msg_t msg = request_buffer.queue[request_buffer.out];           //Guarda a mensagem de connect que o client enviou
    request_buffer.out = (request_buffer.out + 1) % MAX_GAMES;
    request_buffer.count--;
    pthread_mutex_unlock(&request_buffer.mutex);
    
    sem_post(&request_buffer.empty);        //Indica que existe um lugar livre na fila
    
    return msg;
}

// ============================================================================
// TRACKING DE CLIENTES 
// ============================================================================

typedef struct {
    int active;      // 1 se ativo, 0 se não
    int id;          // ID do cliente
    int points;      // Pontuação acumulada
} client_info_t;

static client_info_t clients[MAX_GAMES];        //array global de clientes
static pthread_mutex_t clients_mutex = PTHREAD_MUTEX_INITIALIZER;

// Flag para indicar que SIGUSR1 foi recebido
static volatile sig_atomic_t sigusr1_received = 0;


void sigusr1_handler(int sig) {
    (void)sig;
    sigusr1_received = 1;
}

// Extrai o ID do cliente do nome do pipe
int extract_client_id(const char *pipe_name) {
    
    const char *last_slash = strrchr(pipe_name, '/');
    if (!last_slash || !*(last_slash + 1)) {
        return -1;
    }

    const char *p = last_slash + 1;

    // O client_id no vosso cliente é numérico (ex: "1"), por isso exigimos dígitos no início
    if (!isdigit((unsigned char)*p)) {
        return -1;
    }

    int id = 0;
    while (*p && isdigit((unsigned char)*p)) {
        id = id * 10 + (*p - '0');
        p++;
    }

    return id;
}

// Registra cliente quando conecta
void register_client(int client_id) {
    pthread_mutex_lock(&clients_mutex);

    //Se já existe um cliente ativo com o mesmo ID, não criar um novo slot
    for (int i = 0; i < MAX_GAMES; i++) {
        if (clients[i].active && clients[i].id == client_id) {
            pthread_mutex_unlock(&clients_mutex);
            return;
        }
    }

    for (int i = 0; i < MAX_GAMES; i++) {
        if (!clients[i].active) {
            clients[i].active = 1;
            clients[i].id = client_id;
            clients[i].points = 0;
            break;
        }
    }

    pthread_mutex_unlock(&clients_mutex);
}

// Atualiza pontuação do cliente
void update_client_points(int client_id, int points) {
    pthread_mutex_lock(&clients_mutex);

    for (int i = 0; i < MAX_GAMES; i++) {
        if (clients[i].active && clients[i].id == client_id) {
            clients[i].points = points;
            pthread_mutex_unlock(&clients_mutex);
            return;
        }
    }

    pthread_mutex_unlock(&clients_mutex);
}

// Remove cliente quando desconecta
void unregister_client(int client_id) {
    pthread_mutex_lock(&clients_mutex);
    
    for (int i = 0; i < MAX_GAMES; i++) {
        if (clients[i].active && clients[i].id == client_id) {
            clients[i].active = 0;
            break;
        }
    }
    
    pthread_mutex_unlock(&clients_mutex);
}

// Gera ficheiro com TOP 5 clientes
void generate_top5_file() {
    pthread_mutex_lock(&clients_mutex);
    
    // Copiar clientes ativos
    client_info_t active_clients[MAX_GAMES];
    int count = 0;
    
    for (int i = 0; i < MAX_GAMES; i++) {
        if (clients[i].active) {
            active_clients[count++] = clients[i];
        }
    }
    
    // Ordenar por pontuação (bubble sort simples)
    for (int i = 0; i < count - 1; i++) {
        for (int j = 0; j < count - i - 1; j++) {
            if (active_clients[j].points < active_clients[j + 1].points) {      //se eu quisesse ordem contraria: torcar o sinal < para >
        
                client_info_t temp = active_clients[j];
                active_clients[j] = active_clients[j + 1];
                active_clients[j + 1] = temp;
            }
        }
        
    }
    
    pthread_mutex_unlock(&clients_mutex);
    
    // Escrever ficheiro
    FILE *f = fopen("top5_clients.txt", "w");
    if (!f) {
        perror("Erro ao criar ficheiro top5_clients.txt");
        return;
    }
    
    fprintf(f, "TOP 5 Clientes Ativos\n");
    fprintf(f, "Data: %s\n", ctime(&(time_t){time(NULL)}));
    
    int limit;
    if (count < 5) {
        limit = count;
    } else {
        limit = 5;
    }

    if (limit == 0) {
        fprintf(f, "Nenhum cliente ativo no momento.\n");
    } else {
        for (int i = 0; i < limit; i++) {
            fprintf(f, "%d. Cliente ID %d - %d pontos\n", 
                    i + 1, 
                    active_clients[i].id, 
                    active_clients[i].points);
        }
    }
    
    fclose(f);
}

// ============================================================================
// VARIÁVEIS GLOBAIS
// ============================================================================

static const char *g_levels_dir = NULL;

// ============================================================================
// ESTRUTURA DE SESSÃO 
// ============================================================================

typedef struct {
    board_t board;
    int fd_pedidos;
    int fd_notif;
    int accumulated_points;
    int client_id; // ID do cliente associado à sessão
    pthread_mutex_t trinco;
    int game_running;
    int game_result;
} Session;

// ============================================================================
// FUNÇÕES ORIGINAIS 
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
    //Extrai os argumentos
    pacman_thread_args_t* args = (pacman_thread_args_t*)arg;
    board_t* board = args->board;
    pacman_t* pacman = &board->pacmans[args->pacman_index];
    int fd_pedidos = args->fd_pedidos;
    Session* s = args->session;  // NOVO: usar a sessão


    //Bloqueiar o sinal SIGUSR1 nesta thread
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &mask, NULL);

    //Enquanto o jogo estiver a decorrer, a thread continua
    while (s->game_running) {  // MUDOU: usar s->game_running
        command_t* play;

        pthread_mutex_lock(&s->trinco);  

        if (!s->game_running) {  
            pthread_mutex_unlock(&s->trinco);  
            break;
        }

        if (!pacman->alive) {
            s->game_result = DEAD_PACMAN;  
            s->game_running = 0;  
            pthread_mutex_unlock(&s->trinco); 
            break;
        }

        //Modo Manual
        if (pacman->n_moves == 0) {
            pthread_mutex_unlock(&s->trinco);  

            //Ler o comando do cliente
            char op;
            ssize_t n = read(fd_pedidos, &op, 1);
            
            //Cliente fechou o FIFO, desconexão
            if (n == 0) {
                pthread_mutex_lock(&s->trinco);  
                s->game_result = QUIT_GAME;  
                s->game_running = 0;  
                pthread_mutex_unlock(&s->trinco);  
                break;
            }

           //Erro temporario na leitura
            if (n < 0) {
                sleep_ms(10);
                continue;
            }

            //Cliente pediu desconexão
            if (op == OP_CODE_DISCONNECT) {
                pthread_mutex_lock(&s->trinco);  
                s->game_result = QUIT_GAME;  
                s->game_running = 0;  
                pthread_mutex_unlock(&s->trinco);  
                break;
            }

            if (op != OP_CODE_PLAY) {
                sleep_ms(10);
                continue;
            }


            //Se chegou até aqui é porque o op_code é OP_CODE_PLAY

            //Lê a mensagem do comando que foi enviado pelo cliente
            play_msg_t msg;
            msg.op_code = op;
            ssize_t r = read(fd_pedidos, &msg.command, sizeof(msg.command));
            if (r <= 0) {
                sleep_ms(10);
                continue;
            }

            //Lê agora só o comando(ex: W, A, S, D, Q)
            command_t c;
            c.command = msg.command;
            c.turns = 1;
            c.turns_left = 1;
            play = &c;                  //guarda o comando na var. play, para mais tarde ser usado no move_pacman()

            pthread_mutex_lock(&s->trinco);  

            if (!pacman->alive) {
                s->game_result = DEAD_PACMAN;  
                s->game_running = 0;  
                pthread_mutex_unlock(&s->trinco);  
                break;
            }

            if (play->command == 'Q') {
                s->game_result = QUIT_GAME;  
                s->game_running = 0;  
                pthread_mutex_unlock(&s->trinco);  
                break;
            }


            //Modo Automático
        } else {
            if (pacman->waiting > 0) {
                pacman->waiting--;
                pthread_mutex_unlock(&s->trinco);  
                if (board->tempo > 0) sleep_ms(board->tempo);
                else sleep_ms(10);

                continue;
            }

            //lê o proximo comando do ficheiro .p
            play = &pacman->moves[pacman->current_move % pacman->n_moves];
            if (play->turns_left <= 0) {
                play->turns_left = (play->turns > 0) ? play->turns : 1;
            }

            pacman->current_move++; //Incrementa o índice do próximo comando a ser lido, não esquecendo que é circular
        }

        int result = move_pacman(board, args->pacman_index, play);      //joga o comando lido do cliente ou do ficheiro .p para o pacman

        if (result == REACHED_PORTAL) {
            s->game_result = NEXT_LEVEL;  
            s->game_running = 0;  
            pthread_mutex_unlock(&s->trinco);  
            break;
        }

        if (result == DEAD_PACMAN) {
            s->game_result = DEAD_PACMAN;  
            s->game_running = 0;  
            pthread_mutex_unlock(&s->trinco);  
            break;
        }

        pthread_mutex_unlock(&s->trinco);  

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
    Session* s = args->session;  
    
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &mask, NULL);

    //Enquanto o jogo estiver a decorrer, a thread continua e o fantasma move-se
    while (s->game_running) {  
        pthread_mutex_lock(&s->trinco);  
        
        if (!s->game_running) {  
            pthread_mutex_unlock(&s->trinco);  
            break;
        }
        
        command_t* cmd = &ghost->moves[ghost->current_move % ghost->n_moves];       //Lê o próximo comando do ficheiro .m
        move_ghost(board, args->ghost_index, cmd);                                  //Move o fantasma com o comando lido
        
        if (!board->pacmans[0].alive) {             //Verifica se o pacman morreu
            s->game_result = DEAD_PACMAN;  
            s->game_running = 0;  
            pthread_mutex_unlock(&s->trinco);  
            break;
        }
        
        pthread_mutex_unlock(&s->trinco);  
        
        if (board->tempo > 0) {
            sleep_ms(board->tempo);
        } else {
            sleep_ms(10);
        }
    }
    
    return NULL;
}


//Objetivo da função: enviar constantemente o estado do tabuleiro ao cliente
void* session_manager_thread_fn(void* arg) {
    session_manager_args_t* args = (session_manager_args_t*)arg;
    board_t* board = args->board;
    int fd_notif = args->fd_notif;
    Session* s = args->session;

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &mask, NULL);

    //Enquanto o jogo estiver a decorrer, a thread continua a enviar o estado do tabuleiro ao cliente, se alguma thread definir s->game_running = 0, esta thread também termina
    while (*(args->game_running_ptr)) {

        pthread_mutex_lock(&s->trinco);

        
        // Usamos s->client_id (já guardado em run_single_session)
        update_client_points(s->client_id, board->pacmans[0].points);

        //Construir o header da atualização do tabuleiro
        update_header_t h;
        h.op_code = OP_CODE_BOARD;
        h.width = board->width;
        h.height = board->height;
        h.tempo = board->tempo;
        h.victory = (s->game_result == NEXT_LEVEL);
        h.game_over = (s->game_result == DEAD_PACMAN || s->game_result == QUIT_GAME);
        h.accumulated_points = board->pacmans[0].points;

        //Enviar o header ao cliente
        if (write(fd_notif, &h, sizeof(h)) <= 0) {
            s->game_running = 0;                    //Se não der para enviar, significa que o cliente se desconectou logo o jogo termina
            pthread_mutex_unlock(&s->trinco);
            break;
        }

        //Preparar e enviar o buffer do tabuleiro ao cliente
        int total = board->width * board->height;
        char* buf = malloc(total);
        if (!buf) {
            s->game_running = 0;
            pthread_mutex_unlock(&s->trinco);
            break;
        }

        for (int i = 0; i < total; i++) {
            buf[i] = board->board[i].content;
        }

        if (write(fd_notif, buf, total) <= 0) {
            s->game_running = 0;
            free(buf);
            pthread_mutex_unlock(&s->trinco);
            break;
        }
        free(buf);

        pthread_mutex_unlock(&s->trinco);

        if (board->tempo > 0)
            sleep_ms(board->tempo);
        else
            sleep_ms(100);
    }

    return NULL;
}

int play_board_server(Session *s) {
    board_t *game_board = &s->board;

    s->game_running = 1;  //inicializar na sessão, o jogo está ativo
    s->game_result = CONTINUE_PLAY;  // inicializar na sessão, pacaman ainda não morreu nem ganhou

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

    //cria a trhead do pacman
    if (pthread_create(&pacman_tid, NULL, pacman_thread_fn, &pacman_args) != 0) {
        s->game_running = 0;  
        return QUIT_GAME;
    }

    //cria a thread dos fantasmas
    ghost_thread_args_t ghost_args[MAX_GHOSTS];

    for (int i = 0; i < game_board->n_ghosts; i++) {
        ghost_args[i].board = game_board;
        ghost_args[i].ghost_index = i;
        ghost_args[i].session = s; 

        if (pthread_create(&ghost_tids[i], NULL, ghost_thread_fn, &ghost_args[i]) != 0) {
            s->game_running = 0;  
            break;
        }
        created_ghosts++;
    }
    
    //cria a thread do session manager
    session_manager_args_t session_args = {
        .board = game_board,
        .fd_notif = s->fd_notif,
        .game_running_ptr = &s->game_running, 
        .session = s  
    };

    if (pthread_create(&session_tid, NULL, session_manager_thread_fn, &session_args) != 0) {
        s->game_running = 0; 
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

    return s->game_result;  // retornar o resultado do jogo
}

// ============================================================================
// FUNÇÃO QUE TRATA UMA SESSÃO COMPLETA
// ============================================================================

void run_single_session(connect_msg_t msg) {
    int client_id = extract_client_id(msg.req_pipe);        //Guardar o id do cleinte a partir do nome do pipe
    if (client_id < 0) {
        //Se isto acontecer, o tracking por ID vai falhar e o TOP5 pode ficar a zeros
        fprintf(stderr, "Erro: não consegui extrair client_id do pipe: %s\n", msg.req_pipe);
        return;
    }

    int fd_pedidos = open(msg.req_pipe, O_RDONLY);          //Abrir FiFO, que é o que o clinte vai usar para enviar ao servidor os comandos PLAY e DISCONNECT
    if (fd_pedidos < 0) {
        perror("Erro ao abrir req_pipe");
        return;
    }

    int fd_notif = open(msg.notif_pipe, O_WRONLY);          //Abrir FiFO, que é o servidor que manda ao cliente o estado do jogo
    if (fd_notif < 0) {
        perror("Erro ao abrir notif_pipe");
        close(fd_pedidos);
        return;
    }


//Cliente está bloqueado à espera desta resposta do servidor, assim que o cliente a recebe, a ligação fica estabelecida
    connect_reply_t reply;
    reply.op_code = OP_CODE_CONNECT;
    reply.result = 0;
    if (write(fd_notif, &reply, sizeof(reply)) != (ssize_t)sizeof(reply)) {
        close(fd_pedidos);
        close(fd_notif);
        return;
    }
    //Marca o cliente como ativo e regista na tabela de clientes
    register_client(client_id);

    //Cria a estrutura Session que faz com que cada clietne tenha a sua própria sessão de jogo, ou seja o seu proprio tabuleiro (ex:s.board)
    Session s;
    memset(&s, 0, sizeof(s));
    s.fd_pedidos = fd_pedidos;
    s.fd_notif = fd_notif;
    pthread_mutex_init(&s.trinco, NULL);  // NOVO: inicializar mutex da sessão

    int accumulated_points = 0;
    bool end_game = false;

    s.client_id = client_id;
    s.accumulated_points = 0;

    //Abre diretoria dos niveis
    DIR *directory = opendir(g_levels_dir);
    if (directory == NULL) {
        close(fd_pedidos);
        close(fd_notif);
        pthread_mutex_destroy(&s.trinco);  // NOVO
        unregister_client(client_id);
        return;
    }

    
    update_header_t h;
    int total = 0;
    char *buf = NULL;

    char caminho[1024];
    struct dirent *entry;
    int level_number = 1;

    while (!end_game && (entry = readdir(directory)) != NULL) {     //Permite jogar vários níveis até o cliente morrer ou pedir para sair
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        if (!strstr(entry->d_name, ".lvl"))
            continue;
        if (level_number > MAX_LEVELS)
            break;

        //Carrega o nivel
        snprintf(caminho, sizeof(caminho), "%s/%s", g_levels_dir, entry->d_name);
        parse_level_file_posix(caminho, g_levels_dir);          //lê o ficheiro .lvl linha a linha e guarda a informação no parser
        parser_apply_to_board(&s.board);                 //aplica a informação do parser ao tabuleiro (s.board) 
        snprintf(s.board.level_name, sizeof(s.board.level_name), "Level %d", level_number);
        load_level(&s.board, accumulated_points);         //carrega o tabuleiro com a informação do parser e a pontuação acumulada

        //Constroi a mensagem inicial do tabuleiro 
        h.op_code = OP_CODE_BOARD;
        h.width = s.board.width;
        h.height = s.board.height;
        h.tempo = s.board.tempo;
        h.victory = 0;
        h.game_over = 0;
        h.accumulated_points = s.board.pacmans[0].points;

        //Envia para o cliente pelo notif_pipe o tamanho (sizeof(h)) 
        if (write(s.fd_notif, &h, sizeof(h)) != (ssize_t)sizeof(h)) {
            unload_level(&s.board);
            end_game = true;
            break;
        }

        //O servidor prepara o tabuleiro para enviar ao cliente pelo notif_pipe, ou seja percorre o tabuleiro interno (s.board.board), extrai o conteudo de cada celula e coluca tudo num buffer linear
        total = s.board.width * s.board.height;
        buf = malloc(total);
        if (!buf) {
            unload_level(&s.board);
            end_game = true;
            break;
        }
        for (int i = 0; i < total; i++) {
            buf[i] = s.board.board[i].content;
        }

        //Envia para o cliente pelo notif_pipe o tabuleiro (buffer linear) 
        if (write(s.fd_notif, buf, total) != (ssize_t)total) {
            free(buf);
            buf = NULL;
            unload_level(&s.board);
            end_game = true;
            break;
        }
        free(buf);
        buf = NULL;
        

        int result = play_board_server(&s);


        //Agora o nivel acabou, seja porque o pacman morreu, passou de nivel ou pediu para sair. O servidor tem de enviar ao cliente a atualização final do tabuleiro
        
        //Atualizar a pontuação acumulada
        s.accumulated_points = s.board.pacmans[0].points;
        update_client_points(client_id,  s.board.pacmans[0].points);

        accumulated_points = s.accumulated_points;

        //Construir o headr final do nivel em que diz ao cliente, se ganhou(victory=1), se perdeu(game_over=1) e a pontuação acumulada e o tamanho do tabuleiro
        
        h.op_code = OP_CODE_BOARD;
        h.width = s.board.width;
        h.height = s.board.height;
        h.tempo = s.board.tempo;
        h.victory = (result == NEXT_LEVEL) ? 1 : 0;
        h.game_over = (result == DEAD_PACMAN || result == QUIT_GAME) ? 1 : 0;
        h.accumulated_points = accumulated_points;

        //Envia ao cliente o header final do nivel, e o cliente percebe se o jogo terminou ou se deve continuar a ler tabuleiros para o próximo nível
        if (write(s.fd_notif, &h, sizeof(h)) != (ssize_t)sizeof(h)) {
            unload_level(&s.board);
            end_game = true;
            break;
        }

        //Envia para o cliente o tabuleiro final do nivel
        
        total = s.board.width * s.board.height;
        buf = malloc(total);
        if (!buf) {
            unload_level(&s.board);
            end_game = true;
            break;
        }
        for (int i = 0; i < total; i++) buf[i] = s.board.board[i].content;

        if (write(s.fd_notif, buf, total) != (ssize_t)total) {
            free(buf);
            buf = NULL;
            unload_level(&s.board);
            end_game = true;
            break;
        }
        free(buf);
        buf = NULL;
        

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

    //Caso o jogo tenha terminado porque o cliente chegou ao nivel final, envia um header especial om with= 0 que indica ao clietne que o jogo acabou com vitória
    if (!end_game) {
        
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
    pthread_mutex_destroy(&s.trinco);  
    unregister_client(client_id);
}

// ============================================================================
// THREAD ANFITRIÃ
// ============================================================================

void* host_thread(void* arg) {
    const char *fifo_registo = (const char*)arg;
    
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    pthread_sigmask(SIG_UNBLOCK, &set, NULL);

    struct sigaction sa;
    sa.sa_handler = sigusr1_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGUSR1, &sa, NULL);


    while (1) {
        if (sigusr1_received) {
            sigusr1_received = 0;  // Reset flag
            generate_top5_file();
        }

        int fd_registo = open(fifo_registo, O_RDONLY);      // A thread fica parada aqui até algum cliente abrir o mesmo FIFO em O_WRONLY.
        if (fd_registo < 0) {
            sleep(1);
            continue;
        }
        
        connect_msg_t msg;
        ssize_t n = read(fd_registo, &msg, sizeof(msg));            //O cliente enviou um connect_msg_t com: op_code = OP_CODE_CONNECT; req_pipe = "/tmp/123_request";  notif_pipe = "/tmp/123_notification"
        
        if (n == sizeof(msg) && msg.op_code == OP_CODE_CONNECT) {
            buffer_insert(msg);                 //Pedido colocado na fila de espera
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
    
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &mask, NULL);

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

    g_levels_dir = argv[1];             //Guarda a diretoria dos níveis
    int max_games = atoi(argv[2]);      // Número maximo de jogos simultâneos
    const char *fifo_registo = argv[3]; //Nome do FIFO de registo

    if (max_games <= 0 || max_games > MAX_GAMES) {
        return 1;
    }

    srand((unsigned int)time(NULL));
    open_debug_file("debug.log");

    // NOVO: Inicializar array de clientes
    for (int i = 0; i < MAX_GAMES; i++) {
        clients[i].active = 0;
        clients[i].id = -1;
        clients[i].points = 0;
    }

    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);

/* Bloquear sinal em TODAS AS THREADS QUE VÃO SER CRIADAS */
pthread_sigmask(SIG_BLOCK, &set, NULL);

    unlink(fifo_registo);           // Removes qualquer coisa antiga do FIFO se já existir
    if (mkfifo(fifo_registo, 0666) < 0) {       // Cria o FIFO de registo para os clientes
        if (errno != EEXIST) {
            perror("Erro ao criar FIFO de registo");
            return 1;
        }
    }

    //Inicializar o buffer de pedidos
    request_buffer.in = 0;  
    request_buffer.out = 0;
    request_buffer.count = 0;
    pthread_mutex_init(&request_buffer.mutex, NULL);
    sem_init(&request_buffer.empty, 0, max_games);
    sem_init(&request_buffer.full, 0, 0);

    //Cria a thread host que fica à espera de pedidos de ligação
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