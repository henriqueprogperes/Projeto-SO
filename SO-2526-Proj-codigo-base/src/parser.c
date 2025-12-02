
#include <stdlib.h>
#include <string.h>
#include "board.h"   // para board_t

#define MAX_MON 16
#define MAX_MAP_ROWS 128
#define MAX_NAME 256

// Variáveis globais simples para guardar o que foi lido
static int g_rows = 0;
static int g_cols = 0;
static int g_tempo = 0;
static char g_pac_file[MAX_NAME] = {0};
static char g_mon_files[MAX_MON][MAX_NAME];
static int g_mon_count = 0;

static char* g_map_rows[MAX_MAP_ROWS];
static int g_map_count = 0;

void parser_reset(void) {
    g_rows = 0;
    g_cols = 0;
    g_tempo = 0;
    g_pac_file[0] = '\0';
    g_mon_count = 0;
    for (int i = 0; i < MAX_MON; i++) g_mon_files[i][0] = '\0';
    // limpar mapa
    for (int i = 0; i < g_map_count; i++) {
        free(g_map_rows[i]);
        g_map_rows[i] = NULL;
    }
    g_map_count = 0;
}

// Mantém assinatura simples: recebe buffer e atualiza globais
void parse_line(char *buffer){
    // Ignorar comentários e linhas vazias
    if (!buffer) return;
    // remover newline
    size_t n = strlen(buffer);
    if (n > 0 && (buffer[n-1] == '\n' || buffer[n-1] == '\r')) buffer[n-1] = '\0';
    // ignorar comentário '#'
    if (buffer[0] == '#' || buffer[0] == '\0') return;

    // tokenizar
    char *token = strtok(buffer, " \t");
    if (!token) return;

    if(strcmp(token, "DIM") == 0){
        token = strtok(NULL, " \t");
        if (token) g_rows = atoi(token);
        token = strtok(NULL, " \t");
        if (token) g_cols = atoi(token);
        return;
    }

    if(strcmp(token, "TEMPO") == 0){
        token = strtok(NULL, " \t");
        if (token) g_tempo = atoi(token);
        return;
    }

    if(strcmp(token, "PAC") == 0){
        // PAC <nome-do-ficheiro>
        token = strtok(NULL, " \t");
        if (token) {
            strncpy(g_pac_file, token, sizeof(g_pac_file)-1);
            g_pac_file[sizeof(g_pac_file)-1] = '\0';
        }
        return;
    }

    if(strcmp(token, "MON") == 0){
        // MON <f1> <f2> ...
        g_mon_count = 0;
        char *fname = strtok(NULL, " \t");
        while (fname && g_mon_count < MAX_MON) {
            strncpy(g_mon_files[g_mon_count], fname, sizeof(g_mon_files[0])-1);
            g_mon_files[g_mon_count][sizeof(g_mon_files[0])-1] = '\0';
            g_mon_count++;
            fname = strtok(NULL, " \t");
        }
        return;
    }

    // Se não é nenhum cabeçalho conhecido, assume-se que é linha de mapa
    if (g_map_count < MAX_MAP_ROWS) {
        g_map_rows[g_map_count] = strdup(buffer);
        g_map_count++;
    }
}

// Aplica o que foi capturado no parser diretamente no board
void parser_apply_to_board(board_t *board) {
    if (!board) return;

    // Dimensões e tempo
    if (g_rows > 0) board->height = g_rows;
    if (g_cols > 0) board->width  = g_cols;
    if (g_tempo > 0) board->tempo = g_tempo;

    // Ficheiro do pacman (se existir)
    if (g_pac_file[0] != '\0') {
        // Se existir campo para guardar, por ex. board->pacman_file
        // Ajuste conforme sua struct
        // Exemplo:
        // strncpy(board->pacman_file, g_pac_file, sizeof(board->pacman_file)-1);
        // board->pacman_file[sizeof(board->pacman_file)-1] = '\0';
    }

    // Ficheiros dos monstros (se existirem)
    // Exemplo, caso tenha board->n_ghosts e board->ghosts_files[]:
    // board->n_ghosts = g_mon_count;
    // for (int i = 0; i < g_mon_count; i++) {
    //     strncpy(board->ghosts_files[i], g_mon_files[i], sizeof(board->ghosts_files[0])-1);
    //     board->ghosts_files[i][sizeof(board->ghosts_files[0])-1] = '\0';
    // }

    // Aplicar o mapa: traduz X/o/@ para conteúdo do board
    // Alocar e preencher se necessário
    if (board->width > 0 && board->height > 0 && board->board) {
        int h = board->height;
        int w = board->width;
        for (int y = 0; y < h && y < g_map_count; y++) {
            const char *row = g_map_rows[y];
            int len = (int)strlen(row);
            for (int x = 0; x < w; x++) {
                int idx = y * w + x;
                char ch = (x < len ? row[x] : 'o');
                board->board[idx].has_dot = 0;
                board->board[idx].has_portal = 0;
                switch (ch) {
                    case 'X':
                        board->board[idx].content = 'W'; // parede
                        break;
                    case 'o':
                        board->board[idx].content = ' ';
                        board->board[idx].has_dot = 1;    // espaço com ponto
                        break;
                    case '@':
                        board->board[idx].content = ' ';
                        board->board[idx].has_portal = 1; // portal
                        break;
                    default:
                        board->board[idx].content = ' ';
                        break;
                }
            }
        }
    }
}
