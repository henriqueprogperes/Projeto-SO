//api.c


#include "api.h"
#include "protocol.h"
#include "debug.h"

#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>


struct Session {
  int id;
  int req_pipe;
  int notif_pipe;
  char req_pipe_path[MAX_PIPE_PATH_LENGTH + 1];
  char notif_pipe_path[MAX_PIPE_PATH_LENGTH + 1];
};

static struct Session session = {.id = -1};
int pacman_connect(char const *req_pipe_path, char const *notif_pipe_path, char const *server_pipe_path) {
    printf("entrei aqui\n");
    if (!req_pipe_path || !notif_pipe_path || !server_pipe_path)
        return 1;

    unlink(req_pipe_path);
    unlink(notif_pipe_path);

    if (mkfifo(req_pipe_path, 0666) < 0)
        return 1;

    if (mkfifo(notif_pipe_path, 0666) < 0) {
        unlink(req_pipe_path);
        return 1;
    }

    // Guardar os paths na sessão
    strncpy(session.req_pipe_path, req_pipe_path, MAX_PIPE_PATH_LENGTH);
    strncpy(session.notif_pipe_path, notif_pipe_path, MAX_PIPE_PATH_LENGTH);

    // 1. Abrir FIFO do servidor primeiro
    int server_fd = open(server_pipe_path, O_WRONLY);
    if (server_fd < 0) {
        unlink(req_pipe_path);
        unlink(notif_pipe_path);
        return 1;
    }

    // 2. Enviar mensagem
    connect_msg_t msg = {0};
    msg.op_code = OP_CODE_CONNECT;
    strncpy(msg.req_pipe, req_pipe_path, sizeof(msg.req_pipe)-1);
    strncpy(msg.notif_pipe, notif_pipe_path, sizeof(msg.notif_pipe)-1);

    if (write(server_fd, &msg, sizeof(msg)) != sizeof(msg)) {
        close(server_fd);
        unlink(req_pipe_path);
        unlink(notif_pipe_path);
        return 1;
    }
    close(server_fd);

    printf("Mensagem enviada, a aguardar servidor abrir FIFOs...\n");

    // 3. Abrir req_pipe em O_WRONLY (bloqueante até servidor abrir O_RDONLY)
    int req_fd = open(req_pipe_path, O_WRONLY);
    if (req_fd < 0) {
        unlink(req_pipe_path);
        unlink(notif_pipe_path);
        return 1;
    }

    printf("req_pipe aberto\n");

    // 4. Abrir notif_pipe em O_RDONLY (bloqueante até servidor abrir O_WRONLY)
    int notif_fd = open(notif_pipe_path, O_RDONLY);
    if (notif_fd < 0) {
        close(req_fd);
        unlink(req_pipe_path);
        unlink(notif_pipe_path);
        return 1;
    }

    printf("notif_pipe aberto\n");

    // 5. Ler resposta do servidor
    connect_reply_t reply;
    if (read(notif_fd, &reply, sizeof(reply)) != sizeof(reply)) {
        close(req_fd);
        close(notif_fd);
        unlink(req_pipe_path);
        unlink(notif_pipe_path);
        return 1;
    }

    printf("Resposta recebida: result=%d\n", reply.result);

    if (reply.result != 0) {
        close(req_fd);
        close(notif_fd);
        unlink(req_pipe_path);
        unlink(notif_pipe_path);
        return 1;
    }

    session.req_pipe = req_fd;
    session.notif_pipe = notif_fd;
    session.id = 1;

    printf("Ligação estabelecida com sucesso!\n");

    return 0;
}



int pacman_play(char command) {
    /* Verificar sessão activa */
    if (session.id == -1) {
        return -1;
    }

    /* Construir mensagem PLAY conforme protocol.h */
    play_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.op_code = OP_CODE_PLAY;
    msg.command = (char)command;

    /* Enviar mensagem pelo FIFO de pedidos */
    ssize_t w = write(session.req_pipe, &msg, sizeof(msg));
    if (w != (ssize_t)sizeof(msg)) {
        /* Escrita falhou (por exemplo EPIPE se o servidor fechou) */
        return -1;
    }

    /* Sucesso */
    return 0;
}


int pacman_disconnect() {
    /* Se não houver sessão ativa, sinaliza erro */
    if (session.id == -1) {
        return 1;
    }

    /* Enviar pedido de desconexão pelo FIFO de pedidos */
    char op = OP_CODE_DISCONNECT;
    ssize_t w = write(session.req_pipe, &op, sizeof(op));

    int err = 0;
    if (w != (ssize_t)sizeof(op)) {
        /* escrita falhou (por exemplo, servidor já fechou o outro lado) */
        err = 1;
    }

    /* Fechar descritores abertos (se existirem) */
    if (session.req_pipe >= 0) {
        close(session.req_pipe);
        session.req_pipe = -1;
    }
    if (session.notif_pipe >= 0) {
        close(session.notif_pipe);
        session.notif_pipe = -1;
    }

    /* Apagar os FIFOs do cliente do sistema de ficheiros */
    unlink(session.req_pipe_path);
    unlink(session.notif_pipe_path);

    /* Limpar a sessão */
    session.id = -1;
    session.req_pipe_path[0] = '\0';
    session.notif_pipe_path[0] = '\0';

    /* Retornar 0 em sucesso, 1 em erro (sem usar operador ternário) */
    if (err == 0) {
        return 0;
    } else {
        return 1;
    }
}



Board receive_board_update(void) {
    Board b = {0};
    
    if (session.id == -1) {
        b.game_over = 1;
        return b;
    }

    update_header_t h;
    ssize_t n = read(session.notif_pipe, &h, sizeof(h));

    // Cliente recebeu EOF → servidor fechou pipe
    if (n == 0) {
        b.game_over = 1;
        return b;
    }

    // Leitura incompleta ou erro
    if (n != sizeof(h)) {
        b.game_over = 1;
        return b;
    }

    // Se o servidor enviar OP_CODE_DISCONNECT isolado (1 byte)
    if (h.op_code == OP_CODE_DISCONNECT) {
        b.game_over = 1;
        return b;
    }

    // Validar opcode (deve ser 4)
    if (h.op_code != OP_CODE_BOARD) {
        b.game_over = 1;
        return b;
    }

    // Preencher a estrutura Board
    b.width = h.width;
    b.height = h.height;
    b.tempo = h.tempo;
    b.victory = h.victory;
    b.game_over = h.game_over;
    b.accumulated_points = h.accumulated_points;

    int total = b.width * b.height;
    b.data = malloc(total);

    if (!b.data) {
        b.game_over = 1;
        return b;
    }

    // Ler os chars do tabuleiro
    ssize_t r = read(session.notif_pipe, b.data, total);

    if (r != total) {
        free(b.data);
        b.game_over = 1;
        return b;
    }

    return b;
}
