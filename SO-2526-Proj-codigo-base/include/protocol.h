//protocol.h

#define MAX_PIPE_PATH_LENGTH 40

#ifndef PROTOCOL_H
#define PROTOCOL_H

enum {
  OP_CODE_CONNECT = 1,
  OP_CODE_DISCONNECT = 2,
  OP_CODE_PLAY = 3,
  OP_CODE_BOARD = 4,
};

// Mensagem enviada pelo cliente → servidor
typedef struct {
    char op_code;                 // deve ser 1
    char req_pipe[256];           // caminho do FIFO de pedidos
    char notif_pipe[256];         // caminho do FIFO de notificações
} connect_msg_t;

// Resposta enviada pelo servidor → cliente
typedef struct {
    char op_code;   // deve ser 1
    char result;    // 0 = OK, 1 = erro
} connect_reply_t;

// Mensagem PLAY enviada pelo cliente → servidor
typedef struct {
    char op_code;   // = 3
    char command;   // W, A, S, D, Q
} play_msg_t;

// Header enviado pelo servidor → cliente antes do tabuleiro
typedef struct {
    char op_code;      // = 4
    int width;
    int height;
    int tempo;
    int victory;
    int game_over;
    int accumulated_points;
} update_header_t;

#endif
