#include "bitkv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DB "teste.bkv"

static int checks;
#define CHECK(c) do { checks++; if (!(c)) { \
    fprintf(stderr, "FALHOU %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static bkv_t *open_ok(void)
{
    bkv_t *db;
    CHECK(bkv_open(DB, &db) == BKV_OK);
    return db;
}

static void put(bkv_t *db, const char *k, const char *v)
{
    CHECK(bkv_put(db, k, strlen(k), v, strlen(v)) == BKV_OK);
}

/* v == NULL: a chave não deve existir */
static int has(bkv_t *db, const char *k, const char *v)
{
    char *got;
    size_t n = 0;
    bkv_status st = bkv_get(db, k, strlen(k), &got, &n);
    int ok = v ? st == BKV_OK && n == strlen(v) && memcmp(got, v, n) == 0
               : st == BKV_NOT_FOUND;
    free(got);
    return ok;
}

static size_t slurp(unsigned char *buf, size_t cap)
{
    FILE *f = fopen(DB, "rb");
    CHECK(f != NULL);
    size_t n = fread(buf, 1, cap, f);
    CHECK(n < cap);
    fclose(f);
    return n;
}

static void spit(const unsigned char *buf, size_t n)
{
    FILE *f = fopen(DB, "wb");
    CHECK(f != NULL);
    CHECK(fwrite(buf, 1, n, f) == n);
    fclose(f);
}

static void test_basic(void)
{
    remove(DB);
    bkv_t *db = open_ok();
    put(db, "a", "1");
    put(db, "b", "");
    put(db, "a", "2");
    CHECK(has(db, "a", "2") && has(db, "b", "") && has(db, "c", NULL));
    CHECK(bkv_del(db, "b", 1) == BKV_OK);
    CHECK(bkv_del(db, "b", 1) == BKV_NOT_FOUND);
    CHECK(bkv_close(db) == BKV_OK);

    db = open_ok();
    CHECK(has(db, "a", "2") && has(db, "b", NULL));
    bkv_close(db);
}

static void test_binary_and_limits(void)
{
    remove(DB);
    bkv_t *db = open_ok();
    static char big[BKV_MAX_KEY + 1];
    char *got;
    size_t n;

    CHECK(bkv_put(db, "x\0y", 3, "\0\1\0", 3) == BKV_OK);
    CHECK(bkv_get(db, "x\0y", 3, &got, &n) == BKV_OK);
    CHECK(n == 3 && memcmp(got, "\0\1\0", 3) == 0);
    free(got);
    CHECK(has(db, "x", NULL));
    CHECK(bkv_put(db, "", 0, "v", 1) == BKV_ERR_INVALID);
    CHECK(bkv_put(db, big, BKV_MAX_KEY + 1, "v", 1) == BKV_ERR_INVALID);
    CHECK(bkv_put(db, big, BKV_MAX_KEY, "v", 1) == BKV_OK);
    CHECK(bkv_put(db, "k", 1, "v", (size_t)BKV_MAX_VALUE + 1) == BKV_ERR_INVALID);
    bkv_close(db);
}

/* Simula uma queda em cada byte possível: o que foi concluído antes do corte
 * tem de estar lá, e o banco tem de continuar aceitando escritas. */
static void test_crash_at_every_byte(void)
{
    unsigned char buf[4096];
    unsigned long end[4];
    bkv_stats_t s;

    remove(DB);
    bkv_t *db = open_ok();
    put(db, "um", "primeiro");   bkv_stats(db, &s); end[0] = s.file_bytes;
    put(db, "dois", "segundo");  bkv_stats(db, &s); end[1] = s.file_bytes;
    put(db, "um", "trocado");    bkv_stats(db, &s); end[2] = s.file_bytes;
    bkv_del(db, "dois", 4);      bkv_stats(db, &s); end[3] = s.file_bytes;
    bkv_close(db);

    size_t size = slurp(buf, sizeof buf);
    CHECK(size == end[3]);
    for (size_t cut = 0; cut <= size; cut++) {
        spit(buf, cut);
        db = open_ok();
        CHECK(has(db, "um", cut >= end[2] ? "trocado" : cut >= end[0] ? "primeiro" : NULL));
        CHECK(has(db, "dois", cut >= end[1] && cut < end[3] ? "segundo" : NULL));
        put(db, "novo", "ok");
        bkv_close(db);

        db = open_ok();
        bkv_stats(db, &s);
        CHECK(s.recovered == 0 && has(db, "novo", "ok"));
        bkv_close(db);
    }
}

/* Inverte cada byte do arquivo: nenhum erro pode passar despercebido. */
static void test_corruption_is_detected(void)
{
    unsigned char buf[4096], after[4096];

    remove(DB);
    bkv_t *db = open_ok();
    put(db, "um", "primeiro");
    put(db, "dois", "segundo");
    bkv_close(db);

    size_t size = slurp(buf, sizeof buf);
    for (size_t i = 0; i < size; i++) {
        buf[i] ^= 0xFF;
        spit(buf, size);
        CHECK(bkv_open(DB, &db) == (i < 8 ? BKV_ERR_FORMAT : BKV_ERR_CORRUPT));
        CHECK(db == NULL);
        /* e o arquivo recusado não é alterado */
        CHECK(slurp(after, sizeof after) == size && memcmp(buf, after, size) == 0);
        buf[i] ^= 0xFF;
    }
}

static void test_compact(void)
{
    bkv_stats_t s;
    char v[16];

    remove(DB);
    bkv_t *db = open_ok();
    for (int i = 0; i < 500; i++) {
        sprintf(v, "%d", i);
        put(db, "contador", v);
    }
    put(db, "fixo", "x");
    put(db, "lixo", "x");
    bkv_del(db, "lixo", 4);

    CHECK(bkv_compact(db) == BKV_OK);
    bkv_stats(db, &s);
    CHECK(s.keys == 2 && s.file_bytes == s.live_bytes);
    CHECK(has(db, "contador", "499") && has(db, "fixo", "x"));
    put(db, "depois", "y");
    bkv_close(db);

    db = open_ok();
    CHECK(has(db, "contador", "499") && has(db, "depois", "y") && has(db, "lixo", NULL));
    bkv_close(db);
}

/* Operações aleatórias comparadas com um vetor simples. */
static void test_random_against_model(void)
{
    enum { KEYS = 300, OPS = 20000 };
    static int model[KEYS];
    char k[16], v[16];
    size_t alive = 0;
    bkv_stats_t s;

    remove(DB);
    srand(42);
    bkv_t *db = open_ok();
    for (int op = 1; op <= OPS; op++) {
        int i = rand() % KEYS;
        sprintf(k, "k%d", i);
        sprintf(v, "%d", op);
        if (rand() % 3) {
            put(db, k, v);
            model[i] = op;
        } else {
            CHECK(bkv_del(db, k, strlen(k)) == (model[i] ? BKV_OK : BKV_NOT_FOUND));
            model[i] = 0;
        }
        if (op % 5000 == 0)
            CHECK(bkv_compact(db) == BKV_OK);
        if (op % 3000 == 0) {
            CHECK(bkv_close(db) == BKV_OK);
            db = open_ok();
        }
    }
    for (int i = 0; i < KEYS; i++) {
        sprintf(k, "k%d", i);
        sprintf(v, "%d", model[i]);
        CHECK(has(db, k, model[i] ? v : NULL));
        alive += model[i] != 0;
    }
    bkv_stats(db, &s);
    CHECK(s.keys == alive);
    bkv_close(db);
}

int main(void)
{
    test_basic();
    test_binary_and_limits();
    test_crash_at_every_byte();
    test_corruption_is_detected();
    test_compact();
    test_random_against_model();
    remove(DB);
    printf("ok: %d verificacoes\n", checks);
    return 0;
}
