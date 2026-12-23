/* Tabela hash em memória: chave -> posição do registro no arquivo. */
#ifndef BITKV_INDEX_H
#define BITKV_INDEX_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    char    *key;   /* NULL = posição livre */
    uint32_t klen;
    uint32_t vlen;
    uint32_t hash;
    long     off;   /* início do registro no arquivo */
} entry_t;

typedef struct {
    entry_t *slots;
    size_t   cap;   /* sempre potência de 2 (ou 0) */
    size_t   len;
} index_t;

void     index_free(index_t *ix);
entry_t *index_find(const index_t *ix, const void *key, uint32_t klen);

/* Garante espaço para mais uma chave. Retorna 0 se faltar memória. */
int      index_reserve(index_t *ix);

/* Insere uma chave que ainda não existe; assume a posse de `key`.
 * index_reserve() deve ter sido chamada antes. */
void     index_insert(index_t *ix, char *key, uint32_t klen,
                      uint32_t vlen, long off);
void     index_remove(index_t *ix, entry_t *e);

#endif
