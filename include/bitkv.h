/*
 * bitkv - banco de dados chave-valor embutido, em um único arquivo.
 *
 * Chaves e valores são sequências de bytes: podem conter '\0'.
 * Um bkv_t não pode ser usado por mais de uma thread ao mesmo tempo, e um
 * arquivo não pode ser aberto por mais de um processo ao mesmo tempo.
 */
#ifndef BITKV_H
#define BITKV_H

#include <stddef.h>

#define BKV_MAX_KEY   1024u                  /* 1 KiB  */
#define BKV_MAX_VALUE (16u * 1024u * 1024u)  /* 16 MiB */

typedef struct bkv bkv_t;

typedef enum {
    BKV_OK = 0,
    BKV_NOT_FOUND,    /* a chave não existe                             */
    BKV_ERR_IO,       /* falha de leitura ou escrita                    */
    BKV_ERR_NOMEM,    /* falta de memória                               */
    BKV_ERR_INVALID,  /* chave vazia, ou chave/valor acima do limite    */
    BKV_ERR_FORMAT,   /* o arquivo não é um banco bitkv                 */
    BKV_ERR_CORRUPT,  /* um checksum não confere                        */
    BKV_ERR_FULL      /* o arquivo passaria de 2 GiB                    */
} bkv_status;

typedef struct {
    size_t        keys;        /* chaves vivas                          */
    unsigned long file_bytes;  /* tamanho do arquivo                    */
    unsigned long live_bytes;  /* quanto restaria após bkv_compact()    */
    unsigned long recovered;   /* bytes incompletos descartados ao abrir */
} bkv_stats_t;

/* Abre (ou cria) um banco. Em caso de erro, *out recebe NULL. */
bkv_status bkv_open(const char *path, bkv_t **out);

/* Sincroniza com o disco e libera tudo. Aceita NULL. */
bkv_status bkv_close(bkv_t *db);

bkv_status bkv_put(bkv_t *db, const void *key, size_t klen,
                   const void *val, size_t vlen);

/* *val é alocado com malloc e deve ser liberado com free(). Ele sempre tem
 * um '\0' extra no fim (não contado em *vlen). vlen pode ser NULL. */
bkv_status bkv_get(bkv_t *db, const void *key, size_t klen,
                   char **val, size_t *vlen);

bkv_status bkv_del(bkv_t *db, const void *key, size_t klen);

/* Força a gravação física no disco (fsync). */
bkv_status bkv_sync(bkv_t *db);

/* Reescreve o arquivo só com os dados vivos e o troca de forma atômica. */
bkv_status bkv_compact(bkv_t *db);

/* Chama fn para cada chave, sem ordem definida. Para se fn retornar != 0.
 * fn não pode modificar o banco. */
typedef int (*bkv_iter_fn)(const char *key, size_t klen, size_t vlen, void *ctx);
void bkv_foreach(const bkv_t *db, bkv_iter_fn fn, void *ctx);

void bkv_stats(const bkv_t *db, bkv_stats_t *out);
const char *bkv_strerror(bkv_status st);

#endif
