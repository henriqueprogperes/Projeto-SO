// parser.c

#include <stdlib.h>
#include <string.h>
#include <fcntl.h>      // open, openat
#include <unistd.h>     // read, close
#include <errno.h>
#include "board.h"
#include "parser.h"

static int g_rows = 0;
static int g_cols = 0;
static int g_tempo = 0;
static int g_pac_seen = 0;

// PAC (.p)
static int g_pac_passo = 0;
static int g_pac_pos_x = -1;
static int g_pac_pos_y = -1;
static int g_pac_nmoves = 0;
static command_t g_pac_moves[MAX_MOVES];
static char g_pac_file[MAX_FILENAME];

// MON (.m)
static int g_mon_count = 0;
static int g_mon_passo[MAX_GHOSTS];
static int g_mon_pos_x[MAX_GHOSTS];
static int g_mon_pos_y[MAX_GHOSTS];
static int g_mon_nmoves[MAX_GHOSTS];
static command_t g_mon_moves[MAX_GHOSTS][MAX_MOVES];
static char g_mon_file[MAX_GHOSTS][MAX_FILENAME];

// Mapa (.lvl)
#define MAX_MAP_LINES 512
static char* g_map_lines[MAX_MAP_LINES];
static int g_map_rows = 0;

// Deteta se uma linha pertence ao mapa pelo primeiro caractere
// Detetar linha de mapa pelo primeiro char
static int is_map_start(char c) {
    return (c == 'x' || c == 'X' || c == 'o' || c == 'O' || c == '0' || c == '@');
}

// Duplica uma string
static char* str_dup(const char* s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char* p = (char*)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

// Reinicia o estado do parser
void parser_reset(void) {
    g_rows = 0;
    g_cols = 0;
    g_tempo = 0;
    g_pac_seen = 0;

    g_pac_passo = 0;
    g_pac_pos_x = -1;
    g_pac_pos_y = -1;
    g_pac_nmoves = 0;
    g_pac_file[0] = '\0';
    for (int i = 0; i < MAX_MOVES; i++) {
        g_pac_moves[i].command = '\0';
        g_pac_moves[i].turns = 0;
        g_pac_moves[i].turns_left = 0;
    }

    g_mon_count = 0;
    for (int i = 0; i < MAX_GHOSTS; i++) {
        g_mon_passo[i] = 0;
        g_mon_pos_x[i] = -1;
        g_mon_pos_y[i] = -1;
        g_mon_nmoves[i] = 0;
        g_mon_file[i][0] = '\0';
        for (int m = 0; m < MAX_MOVES; m++) {
            g_mon_moves[i][m].command = '\0';
            g_mon_moves[i][m].turns = 0;
            g_mon_moves[i][m].turns_left = 0;
        }
    }

    // Limpar mapa temporário
    for (int i = 0; i < g_map_rows; i++) {
        free(g_map_lines[i]);
        g_map_lines[i] = NULL;
    }
    g_map_rows = 0;
}

// Processa uma linha do ficheiro .p (Pacman)
static void parse_pac_line_cb(char *line) {
    
    if (!line || line[0] == '\0') return;
    if (line[0] == '#') return;

    char *tok = strtok(line, " \t");
    if (!tok) return;

    if (strcmp(tok, "PASSO") == 0) {
        char *num = strtok(NULL, " \t");
        if (num) {
            int val = atoi(num);
            if (val >= 0) g_pac_passo = val;  // VERIFICAÇÃO: só valores não-negativos
        }
        return;
    }
    if (strcmp(tok, "POS") == 0) {
        char *ly = strtok(NULL, " \t");
        char *lx = strtok(NULL, " \t");
        if (ly && lx) {
            int y = atoi(ly);
            int x = atoi(lx);
            // VERIFICAÇÃO: posições não-negativas (limites do tabuleiro são verificados depois)
            if (x >= 0 && y >= 0) {
                g_pac_pos_y = y;
                g_pac_pos_x = x;
            }
        }
        return;
    }
    if (strcmp(tok, "T") == 0) {
        char *num = strtok(NULL, " \t");
        if (num && g_pac_nmoves < MAX_MOVES) {  // VERIFICAÇÃO: não exceder MAX_MOVES
            int t = atoi(num);
            if (t > 0) {  // VERIFICAÇÃO: turns deve ser positivo
                g_pac_moves[g_pac_nmoves].command = 'T';
                g_pac_moves[g_pac_nmoves].turns = t;
                g_pac_moves[g_pac_nmoves].turns_left = t;
                g_pac_nmoves++;
            }
        }
        return;
    }
    if (strlen(tok) == 1) {
        char cmd = tok[0];
        if ((cmd == 'A' || cmd == 'D' || cmd == 'W' || cmd == 'S' || cmd == 'R' || cmd == 'C' || cmd == 'G') 
            && g_pac_nmoves < MAX_MOVES) {  // VERIFICAÇÃO: não exceder MAX_MOVES
            g_pac_moves[g_pac_nmoves].command = cmd;
            g_pac_moves[g_pac_nmoves].turns = 1;
            g_pac_moves[g_pac_nmoves].turns_left = 1;
            g_pac_nmoves++;
        }
    }
}

// Processa uma linha do ficheiro .m (Monstro)
static void parse_mon_line_cb(int idx, char *line) {
    if (idx < 0 || idx >= MAX_GHOSTS || !line || line[0] == '\0') return;  // VERIFICAÇÃO: índice válido
    if (line[0] == '#') return;

    char *tok = strtok(line, " \t");
    if (!tok) return;

    if (strcmp(tok, "PASSO") == 0) {
        char *num = strtok(NULL, " \t");
        if (num) {
            int val = atoi(num);
            if (val >= 0) g_mon_passo[idx] = val;  // VERIFICAÇÃO: só valores não-negativos
        }
        return;
    }
    if (strcmp(tok, "POS") == 0) {
        char *ly = strtok(NULL, " \t");
        char *lx = strtok(NULL, " \t");
        if (ly && lx) {
            int y = atoi(ly);
            int x = atoi(lx);
            // VERIFICAÇÃO: posições não-negativas
            if (x >= 0 && y >= 0) {
                g_mon_pos_y[idx] = y;
                g_mon_pos_x[idx] = x;
            }
        }
        return;
    }
    if (strcmp(tok, "T") == 0) {
        char *num = strtok(NULL, " \t");
        if (num && g_mon_nmoves[idx] < MAX_MOVES) {  // VERIFICAÇÃO: não exceder MAX_MOVES
            int t = atoi(num);
            if (t > 0) {  // VERIFICAÇÃO: turns deve ser positivo
                g_mon_moves[idx][g_mon_nmoves[idx]].command = 'T';
                g_mon_moves[idx][g_mon_nmoves[idx]].turns = t;
                g_mon_moves[idx][g_mon_nmoves[idx]].turns_left = t;
                g_mon_nmoves[idx]++;
            }
        }
        return;
    }
    if (strlen(tok) == 1) {
        char cmd = tok[0];
        if ((cmd == 'A' || cmd == 'D' || cmd == 'W' || cmd == 'S' || cmd == 'R' || cmd == 'C')
            && g_mon_nmoves[idx] < MAX_MOVES) {  // VERIFICAÇÃO: não exceder MAX_MOVES
            g_mon_moves[idx][g_mon_nmoves[idx]].command = cmd;
            g_mon_moves[idx][g_mon_nmoves[idx]].turns = 1;
            g_mon_moves[idx][g_mon_nmoves[idx]].turns_left = 1;
            g_mon_nmoves[idx]++;
        }
    }
}

// Lê e processa ficheiro .p do Pacman
static void read_pac_file(const char *levels_dir, const char *fname) {
    if (!fname || !fname[0]) return;
    
    // VERIFICAÇÃO: copiar com limite
    strncpy(g_pac_file, fname, sizeof(g_pac_file)-1);
    g_pac_file[sizeof(g_pac_file)-1] = '\0';

    int dfd = -1;
    if (levels_dir && levels_dir[0] != '\0')
        dfd = open(levels_dir, O_RDONLY);
    else
        dfd = open(".", O_RDONLY);
    if (dfd < 0) return;

    int fd = openat(dfd, fname, O_RDONLY);
    close(dfd);
    if (fd < 0) return;

    char buf[4096];
    char line[512];
    size_t line_len = 0;
    ssize_t nread;
    
    while ((nread = read(fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < nread; i++) {
            char c = buf[i];
            if (c == '\r') continue;
            if (c == '\n') {
                line[line_len] = '\0';
                parse_pac_line_cb(line);  // processar a linha
                line_len = 0;
            } else {
                if (line_len + 1 < sizeof(line)) {  // VERIFICAÇÃO: não exceder buffer
                    line[line_len++] = c;
                }
            }
        }
    }
    
    // última linha sem \n
    if (line_len > 0) {
        line[line_len] = '\0';
        parse_pac_line_cb(line);
    }

    close(fd);
}

// Lê e processa ficheiro .m de um monstro
static void read_mon_file(const char *levels_dir, const char *fname, int idx) {
    if (!fname || !fname[0] || idx < 0 || idx >= MAX_GHOSTS) return;  // VERIFICAÇÃO: índice válido

    // VERIFICAÇÃO: copiar com limite
    strncpy(g_mon_file[idx], fname, sizeof(g_mon_file[idx])-1);
    g_mon_file[idx][sizeof(g_mon_file[idx])-1] = '\0';

    int dfd = -1;
    if (levels_dir && levels_dir[0] != '\0')
        dfd = open(levels_dir, O_RDONLY);
    else
        dfd = open(".", O_RDONLY);
    if (dfd < 0) return;

    int fd = openat(dfd, fname, O_RDONLY);
    close(dfd);
    if (fd < 0) return;

    char buf[4096];
    char line[512];
    size_t line_len = 0;
    ssize_t nread;
    
    while ((nread = read(fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < nread; i++) {
            char c = buf[i];
            if (c == '\r') continue;
            if (c == '\n') {
                line[line_len] = '\0';
                parse_mon_line_cb(idx, line);  // processar a linha do monstro idx
                line_len = 0;
            } else {
                if (line_len + 1 < sizeof(line)) {  // VERIFICAÇÃO: não exceder buffer
                    line[line_len++] = c;
                }
            }
        }
    }
    
    // última linha sem \n
    if (line_len > 0) {
        line[line_len] = '\0';
        parse_mon_line_cb(idx, line);
    }

    close(fd);
}

// Processa uma linha do ficheiro .lvl
void parse_line(char *buffer, const char *levels_dir) {

    if (!buffer) return;

    size_t n = strlen(buffer);      //calcula o tamanho da linha do buffer

    if (n > 0 && (buffer[n-1] == '\n' || buffer[n-1] == '\r')){     //remove o \n ou \r do final da linha alterando por \0
        buffer[n-1] = '\0';
    }
    if (buffer[0] == '#' || buffer[0] == '\0') return;  //ignorar comentários e linhas vazias

    char original[512];
    size_t copy_len = strlen(buffer);

    if (copy_len >= sizeof(original)){  // VERIFICAÇÃO: limitar cópia
        copy_len = sizeof(original) - 1;
    }

    memcpy(original, buffer, copy_len);
    original[copy_len] = '\0';

    // Verifica se é linha de mapa
    // Se começar por x/X, o/O, 0, @ é linha de mapa
    if (is_map_start(original[0])) {
        if (g_map_rows < MAX_MAP_LINES) {  // VERIFICAÇÃO: não exceder MAX_MAP_LINES
            g_map_lines[g_map_rows] = str_dup(original);        //guarda no array de linhas lidas do mapa na posiçao g_map_rows 
            if (g_map_lines[g_map_rows]) g_map_rows++;
        }
        return;
    }

    // Tokeniza e processa comandos do ficheiro .lvl
    char *token = strtok(buffer, " \t\n");
    if (!token) return;

    // Processa dimensões do tabuleiro
    if (strcmp(token, "DIM") == 0) {
        token = strtok(NULL, " \t\n");
        if (token) {
            int val = atoi(token);
            if (val > 0 && val <= 1000) g_rows = val;  // VERIFICAÇÃO: dimensões razoáveis (1-1000)
        }
        token = strtok(NULL, " \t\n");
        if (token) {
            int val = atoi(token);
            if (val > 0 && val <= 1000) g_cols = val;  // VERIFICAÇÃO: dimensões razoáveis (1-1000)
        }
        return;                                 //atoi converte string para inteiro
    }

    // Processa tempo do jogo
    if (strcmp(token, "TEMPO") == 0) {
        token = strtok(NULL, " \t\n");
        if (token) {
            int val = atoi(token);
            if (val >= 0) g_tempo = val;  // VERIFICAÇÃO: tempo não-negativo
        }
        return;                                 //atoi converte string para inteiro
    }

    // Processa ficheiro do Pacman
    if (strcmp(token, "PAC") == 0) {
        char *fname = strtok(NULL, " \t\n");
        if (fname){
            g_pac_seen = 1;
            read_pac_file(levels_dir, fname);
        }
        return;
    }

    // Processa ficheiros dos monstros
    if (strcmp(token, "MON") == 0) {
        g_mon_count = 0;

        char *fname = strtok(NULL, " \t\n");
        while (fname && g_mon_count < MAX_GHOSTS) {  // VERIFICAÇÃO: não exceder MAX_GHOSTS
            strncpy(g_mon_file[g_mon_count], fname, sizeof(g_mon_file[g_mon_count]) - 1);
            g_mon_file[g_mon_count][sizeof(g_mon_file[g_mon_count]) - 1] = '\0';
            g_mon_nmoves[g_mon_count] = 0;
            g_mon_passo[g_mon_count] = 0;
            g_mon_pos_x[g_mon_count] = -1;
            g_mon_pos_y[g_mon_count] = -1;

            g_mon_count++;
            fname = strtok(NULL, " \t\n");
        }

        for (int i = 0; i < g_mon_count; i++) {
            read_mon_file(levels_dir, g_mon_file[i], i);
        }

        return;
    }



    // Linhas desconhecidas são ignoradas
    // outras linhas são ignoradas
}

// Aplica dados processados ao tabuleiro
void parser_apply_to_board(board_t *board) {
    if (!board) return;

    // VERIFICAÇÃO: dimensões razoáveis
    if (g_rows > 0 && g_rows <= 1000) board->height = g_rows;
    if (g_cols > 0 && g_cols <= 1000) board->width  = g_cols;
    if (g_tempo >= 0) board->tempo = g_tempo;

    // Aloca memória para o tabuleiro se necessário
    if (board->width > 0 && board->height > 0 && board->board == NULL) {
        // VERIFICAÇÃO: evitar overflow na multiplicação
        size_t total_cells = (size_t)board->width * (size_t)board->height;
        if (total_cells > 0 && total_cells <= 1000000) {  // máximo 1 milhão de células
            board->board = calloc(total_cells, sizeof(*board->board));
        }
    }

    // Inicializar o tabuleiro a vazio
    if (board->board) {
        for (int y = 0; y < board->height; y++) {
            for (int x = 0; x < board->width; x++) {
                int idx = y * board->width + x;
                board->board[idx].content = ' ';
                board->board[idx].has_dot = 0;
                board->board[idx].has_portal = 0;
            }
        }
    }

    // Aplica mapa lido ao tabuleiro: x->W, o/0->dot, @->portal
    // Aplicar mapa lido: x->W, o/0->dot, @->portal
    if (board->board && g_map_rows > 0) {
        
        int rows_to_copy;
        if (g_map_rows < board->height) {
            rows_to_copy = g_map_rows;
        } else {
            rows_to_copy = board->height;
        }
        for (int y = 0; y < rows_to_copy; y++) {
            const char* line = g_map_lines[y] ? g_map_lines[y] : "";
            size_t len = strlen(line);
            int cols_to_copy = (len < (size_t)board->width) ? (int)len : board->width;

            for (int x = 0; x < cols_to_copy; x++) {
                int idx = y * board->width + x;
                char c = line[x];
                if (c == 'x' || c == 'X') {
                    board->board[idx].content = 'W';
                    board->board[idx].has_dot = 0;
                    board->board[idx].has_portal = 0;
                } else if (c == 'o' || c == 'O' || c == '0') {
                    board->board[idx].content = ' ';
                    board->board[idx].has_dot = 1;
                    board->board[idx].has_portal = 0;
                } else if (c == '@') {
                    board->board[idx].content = ' ';
                    board->board[idx].has_portal = 1;
                    board->board[idx].has_dot = 0;
                } else if (c == ' ') {
                    board->board[idx].content = ' ';
                    board->board[idx].has_dot = 0;
                    board->board[idx].has_portal = 0;
                } else {
                    // desconhecido: tratar como chão
                    board->board[idx].content = ' ';
                    board->board[idx].has_dot = 0;
                    board->board[idx].has_portal = 0;
                }
            }
        }
    }

    // Configura Pacman
    // Pacman
    if (board->n_pacmans <= 0) board->n_pacmans = 1;
    if (board->pacmans == NULL) {
        board->pacmans = calloc(board->n_pacmans, sizeof(*board->pacmans));
    }
    
    if (board->pacmans) {  // VERIFICAÇÃO: malloc pode falhar
        pacman_t *p = &board->pacmans[0];

        // Se não houver ficheiro .p, Pacman é controlado pelo utilizador
        if (!g_pac_seen) {
            p->n_moves = 0;        // utilizador controla
            p->current_move = 0;
            p->waiting = 0;
            p->passo = 0;
        } else {
            // Carrega dados do ficheiro .p
            p->passo = g_pac_passo;
            p->waiting = g_pac_passo;
            if (g_pac_pos_x >= 0 && g_pac_pos_y >= 0) {
                p->pos_x = g_pac_pos_x;
                p->pos_y = g_pac_pos_y;
            }
            p->n_moves = g_pac_nmoves;
            p->current_move = 0;
            for (int i = 0; i < g_pac_nmoves && i < MAX_MOVES; i++) {  // VERIFICAÇÃO: limitar cópia
                p->moves[i] = g_pac_moves[i];
            }
            strncpy(board->pacman_file, g_pac_file, sizeof(board->pacman_file)-1);
            board->pacman_file[sizeof(board->pacman_file)-1] = '\0';
        }
    }

    // Configura monstros
    // Monstros
    if (g_mon_count > 0) {
        // VERIFICAÇÃO: limitar ao máximo
        int safe_count = (g_mon_count <= MAX_GHOSTS) ? g_mon_count : MAX_GHOSTS;
        board->n_ghosts = safe_count;
        
        if (board->ghosts == NULL) {
            board->ghosts = calloc(board->n_ghosts, sizeof(*board->ghosts));
        }
        
        if (board->ghosts) {  // VERIFICAÇÃO: malloc pode falhar
            for (int i = 0; i < safe_count; i++) {
                ghost_t *g = &board->ghosts[i];
                g->passo = g_mon_passo[i];
                g->waiting = g_mon_passo[i];
                g->pos_x = g_mon_pos_x[i];
                g->pos_y = g_mon_pos_y[i];
                g->current_move = 0;
                g->charged = 0;

                // VERIFICAÇÃO: limitar número de movimentos
                int safe_moves = (g_mon_nmoves[i] <= MAX_MOVES) ? g_mon_nmoves[i] : MAX_MOVES;
                g->n_moves = safe_moves;
                
                for (int m = 0; m < safe_moves; m++) {
                    g->moves[m] = g_mon_moves[i][m];
                }

                strncpy(board->ghosts_files[i], g_mon_file[i], sizeof(board->ghosts_files[i])-1);
                board->ghosts_files[i][sizeof(board->ghosts_files[i])-1] = '\0';
            }
        }
    }

    // Libertar mapa temporário
    for (int i = 0; i < g_map_rows; i++) {
        free(g_map_lines[i]);
        g_map_lines[i] = NULL;
    }
    g_map_rows = 0;
}