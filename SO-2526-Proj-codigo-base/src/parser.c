#include <stdlib.h>  // Precisa incluir isto
#include <string.h>

void parse_line(char *buffer){
    char *token = strtok(buffer, " \t\n");  // Inclui espaço!

    if(strcmp(token, "DIM") == 0){
        token = strtok(NULL, " \t\n");
        int linhas = atoi(token);  // Converte string "10" para int 10
        
        token = strtok(NULL, " \t\n");
        int colunas = atoi(token);  // Converte string "20" para int 20
    }

    if(strcmp(token, "TEMPO") == 0){
        token = strtok(NULL, " \t\n");
        int tempo = atoi(token);  // Converte para inteiro
    }

    if(strcmp(token, "PAC") == 0){
        token = strtok(NULL, " \t\n");
        int linha = atoi(token);
        
        token = strtok(NULL, " \t\n");
        int coluna = atoi(token);
    }

    if(strcmp(token, "MON") == 0){
        token = strtok(NULL, " \t\n");
        int linha = atoi(token);
        
        token = strtok(NULL, " \t\n");
        int coluna = atoi(token);
        
        token = strtok(NULL, " \t\n");
        char tipo = token[0];
    }
}