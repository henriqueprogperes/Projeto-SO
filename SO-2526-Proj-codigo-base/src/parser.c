#include <stdlib.h>
#include <string.h>

void parse_line(char *buffer){  //mandar as linhas do ficheiro uma de cada vez
    char *token = strtok(buffer, " \t\n"); //obter o token da linha

    if(token == NULL) return; // verificar linha vazia

    if(strcmp(token, "DIM") == 0){ //verifica se a string e igual ao token
        token = strtok(NULL, " \t\n"); //diz para comecar da ultima posicao
        int linhas = atoi(token); //transforma numero de string em inteiro
        
        token = strtok(NULL, " \t\n"); //diz para comecar da ultima posicao 
        int colunas = atoi(token);
    }

    if(strcmp(token, "TEMPO") == 0){
        token = strtok(NULL, " \t\n");
        int tempo = atoi(token);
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