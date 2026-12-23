/*
 * Formato do arquivo (inteiros em little-endian):
 *
 *   "BITKV01\n"                                     8 bytes, uma vez
 *   crc_cab | klen | vlen | crc_dados | chave | valor   repetido
 *
 * crc_cab cobre klen, vlen e crc_dados; crc_dados cobre chave e valor.
 * vlen == TOMBSTONE marca uma remoção.
 *
 * O arquivo só cresce pelo fim. Uma queda no meio de uma escrita deixa, no
 * máximo, um registro incompleto no final, que é descartado ao abrir. Já um
 * registro completo com checksum errado é corrupção de verdade: nesse caso o
 * banco se recusa a abrir em vez de apagar dados em silêncio.
 */
#include "bitkv.h"
#include "index.h"
#include "platform.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC      "BITKV01\n"
#define MAGIC_LEN  8
#define HDR_LEN    16
#define TOMBSTONE  0xFFFFFFFFu
#define MAX_FILE   0x7FFFFFFFL

struct bkv {
    FILE         *f;
    char         *path;
    long          tail;       /* onde o próximo registro será escrito */
    long          live;       /* bytes de registros ainda válidos      */
    unsigned long recovered;
    index_t       ix;
};

/* ---------- utilidades ---------- */

static uint32_t crc32_bytes(const void *data, size_t n)
{
    static uint32_t table[256];
    if (!table[1]) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    }
    const unsigned char *p = data;
    uint32_t c = 0xFFFFFFFFu;
    while (n--)
        c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static void put_u32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static uint32_t get_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static long record_size(uint32_t klen, uint32_t vlen)
{
    return HDR_LEN + (long)klen + (vlen == TOMBSTONE ? 0 : (long)vlen);
}

static int valid_key(const void *key, size_t klen)
{
    return key && klen > 0 && klen <= BKV_MAX_KEY;
}

static char *concat(const char *a, const char *b)
{
    size_t n = strlen(a), m = strlen(b);
    char *s = malloc(n + m + 1);
    if (s) {
        memcpy(s, a, n);
        memcpy(s + n, b, m + 1);
    }
    return s;
}

/* Sem buffer do stdio: cada registro vira uma única escrita, e uma falha não
 * deixa bytes pendentes para serem gravados mais tarde no lugar errado. */
static FILE *open_unbuffered(const char *path, const char *mode)
{
    FILE *f = fopen(path, mode);
    if (f)
        setvbuf(f, NULL, _IONBF, 0);
    return f;
}

/* ---------- índice ---------- */

/* Aplica um registro ao índice, igual ao carregar e ao escrever. */
static bkv_status apply(bkv_t *db, const void *key, uint32_t klen,
                        uint32_t vlen, long off)
{
    entry_t *e = index_find(&db->ix, key, klen);

    if (vlen == TOMBSTONE) {
        if (e) {
            db->live -= record_size(e->klen, e->vlen);
            index_remove(&db->ix, e);
        }
        return BKV_OK;
    }
    if (e) {
        db->live -= record_size(e->klen, e->vlen);
        e->vlen = vlen;
        e->off = off;
    } else {
        char *copy;
        if (!index_reserve(&db->ix) || !(copy = malloc(klen)))
            return BKV_ERR_NOMEM;
        memcpy(copy, key, klen);
        index_insert(&db->ix, copy, klen, vlen, off);
    }
    db->live += record_size(klen, vlen);
    return BKV_OK;
}

/* ---------- leitura do log ---------- */

/* Lê o arquivo do início ao fim e reconstrói o índice. Ao retornar BKV_OK,
 * db->tail é o fim do último registro completo e *size o tamanho real. */
static bkv_status replay(bkv_t *db, FILE *f, long *size)
{
    unsigned char hdr[HDR_LEN];
    unsigned char *buf = NULL;
    size_t cap = 0;
    bkv_status st = BKV_OK;

    if (fseek(f, 0, SEEK_END) != 0 || (*size = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0)
        return BKV_ERR_IO;

    size_t want = *size < MAGIC_LEN ? (size_t)*size : MAGIC_LEN;
    if (fread(hdr, 1, want, f) != want)
        return BKV_ERR_IO;
    if (memcmp(hdr, MAGIC, want) != 0)
        return BKV_ERR_FORMAT;
    if (want < MAGIC_LEN) {     /* vazio, ou queda durante a criação */
        db->tail = 0;
        return BKV_OK;
    }

    long pos = MAGIC_LEN;
    while (*size - pos >= HDR_LEN) {
        if (fread(hdr, 1, HDR_LEN, f) != HDR_LEN) { st = BKV_ERR_IO; break; }

        uint32_t klen = get_u32(hdr + 4), vlen = get_u32(hdr + 8);
        if (crc32_bytes(hdr + 4, HDR_LEN - 4) != get_u32(hdr) ||
            klen == 0 || klen > BKV_MAX_KEY ||
            (vlen != TOMBSTONE && vlen > BKV_MAX_VALUE)) {
            st = BKV_ERR_CORRUPT;
            break;
        }

        long total = record_size(klen, vlen);
        if (*size - pos < total)
            break;              /* registro incompleto no fim */

        size_t n = (size_t)(total - HDR_LEN);
        if (n > cap) {
            unsigned char *bigger = realloc(buf, n);
            if (!bigger) { st = BKV_ERR_NOMEM; break; }
            buf = bigger;
            cap = n;
        }
        if (fread(buf, 1, n, f) != n) { st = BKV_ERR_IO; break; }
        if (crc32_bytes(buf, n) != get_u32(hdr + 12)) { st = BKV_ERR_CORRUPT; break; }

        st = apply(db, buf, klen, vlen, pos);
        if (st != BKV_OK)
            break;
        pos += total;
    }
    free(buf);
    db->tail = pos;
    return st;
}

/* Lê do disco o registro de `e` (cabeçalho, chave e valor) e o confere. */
static bkv_status read_record(bkv_t *db, const entry_t *e, unsigned char **out)
{
    size_t n = (size_t)record_size(e->klen, e->vlen);
    unsigned char *rec = malloc(n + 1);     /* +1 para o '\0' do bkv_get */
    if (!rec)
        return BKV_ERR_NOMEM;

    if (fseek(db->f, e->off, SEEK_SET) != 0 || fread(rec, 1, n, db->f) != n) {
        clearerr(db->f);
        free(rec);
        return BKV_ERR_IO;
    }
    if (crc32_bytes(rec + 4, HDR_LEN - 4) != get_u32(rec) ||
        crc32_bytes(rec + HDR_LEN, n - HDR_LEN) != get_u32(rec + 12) ||
        get_u32(rec + 4) != e->klen || get_u32(rec + 8) != e->vlen ||
        memcmp(rec + HDR_LEN, e->key, e->klen) != 0) {
        free(rec);
        return BKV_ERR_CORRUPT;
    }
    *out = rec;
    return BKV_OK;
}

/* ---------- escrita ---------- */

static bkv_status append(bkv_t *db, const void *key, uint32_t klen,
                         const void *val, uint32_t vlen)
{
    long total = record_size(klen, vlen);
    if (total > MAX_FILE - db->tail)
        return BKV_ERR_FULL;

    unsigned char *rec = malloc((size_t)total);
    if (!rec)
        return BKV_ERR_NOMEM;
    size_t body = (size_t)total - HDR_LEN;
    memcpy(rec + HDR_LEN, key, klen);
    if (body > klen)
        memcpy(rec + HDR_LEN + klen, val, body - klen);
    put_u32(rec + 4, klen);
    put_u32(rec + 8, vlen);
    put_u32(rec + 12, crc32_bytes(rec + HDR_LEN, body));
    put_u32(rec, crc32_bytes(rec + 4, HDR_LEN - 4));

    bkv_status st = BKV_OK;
    if (fseek(db->f, db->tail, SEEK_SET) != 0 ||
        fwrite(rec, 1, (size_t)total, db->f) != (size_t)total)
        st = BKV_ERR_IO;
    else
        st = apply(db, key, klen, vlen, db->tail);
    free(rec);

    if (st == BKV_OK) {
        db->tail += total;
    } else {
        /* desfaz: o arquivo volta a terminar no último registro bom */
        clearerr(db->f);
        plat_truncate(db->f, db->tail);
    }
    return st;
}

/* ---------- API ---------- */

bkv_status bkv_open(const char *path, bkv_t **out)
{
    *out = NULL;
    bkv_t *db = calloc(1, sizeof *db);
    if (!db)
        return BKV_ERR_NOMEM;

    bkv_status st = BKV_OK;
    long size = 0;
    if (!(db->path = concat(path, ""))) {
        st = BKV_ERR_NOMEM;
        goto fail;
    }

    FILE *in = fopen(path, "rb");
    if (in) {
        st = replay(db, in, &size);
        fclose(in);
        if (st != BKV_OK)
            goto fail;
        db->f = open_unbuffered(path, "r+b");
    } else if (errno == ENOENT) {
        db->f = open_unbuffered(path, "w+b");
    }
    if (!db->f) {
        st = BKV_ERR_IO;
        goto fail;
    }

    if (size > db->tail) {
        if (plat_truncate(db->f, db->tail) != 0) {
            st = BKV_ERR_IO;
            goto fail;
        }
        db->recovered = (unsigned long)(size - db->tail);
    }
    if (db->tail == 0) {
        if (fseek(db->f, 0, SEEK_SET) != 0 ||
            fwrite(MAGIC, 1, MAGIC_LEN, db->f) != MAGIC_LEN) {
            st = BKV_ERR_IO;
            goto fail;
        }
        db->tail = MAGIC_LEN;
    }
    *out = db;
    return BKV_OK;

fail:
    if (db->f)
        fclose(db->f);
    index_free(&db->ix);
    free(db->path);
    free(db);
    return st;
}

bkv_status bkv_close(bkv_t *db)
{
    if (!db)
        return BKV_OK;
    bkv_status st = bkv_sync(db);
    if (db->f && fclose(db->f) != 0)
        st = BKV_ERR_IO;
    index_free(&db->ix);
    free(db->path);
    free(db);
    return st;
}

bkv_status bkv_put(bkv_t *db, const void *key, size_t klen,
                   const void *val, size_t vlen)
{
    if (!valid_key(key, klen) || vlen > BKV_MAX_VALUE || (!val && vlen))
        return BKV_ERR_INVALID;
    if (!db->f)
        return BKV_ERR_IO;
    return append(db, key, (uint32_t)klen, val, (uint32_t)vlen);
}

bkv_status bkv_get(bkv_t *db, const void *key, size_t klen,
                   char **val, size_t *vlen)
{
    *val = NULL;
    if (!valid_key(key, klen))
        return BKV_ERR_INVALID;
    if (!db->f)
        return BKV_ERR_IO;

    entry_t *e = index_find(&db->ix, key, (uint32_t)klen);
    if (!e)
        return BKV_NOT_FOUND;

    unsigned char *rec;
    bkv_status st = read_record(db, e, &rec);
    if (st != BKV_OK)
        return st;

    /* reaproveita o buffer: move o valor para o começo */
    memmove(rec, rec + HDR_LEN + e->klen, e->vlen);
    rec[e->vlen] = '\0';
    *val = (char *)rec;
    if (vlen)
        *vlen = e->vlen;
    return BKV_OK;
}

bkv_status bkv_del(bkv_t *db, const void *key, size_t klen)
{
    if (!valid_key(key, klen))
        return BKV_ERR_INVALID;
    if (!db->f)
        return BKV_ERR_IO;
    if (!index_find(&db->ix, key, (uint32_t)klen))
        return BKV_NOT_FOUND;
    return append(db, key, (uint32_t)klen, NULL, TOMBSTONE);
}

bkv_status bkv_sync(bkv_t *db)
{
    return db->f && plat_sync(db->f) == 0 ? BKV_OK : BKV_ERR_IO;
}

bkv_status bkv_compact(bkv_t *db)
{
    if (!db->f)
        return BKV_ERR_IO;

    bkv_status st = BKV_OK;
    long pos = MAGIC_LEN;
    char *tmp = concat(db->path, ".compact");
    long *offs = malloc((db->ix.cap + 1) * sizeof *offs);
    FILE *out = tmp && offs ? fopen(tmp, "wb") : NULL;
    if (!out) {
        st = tmp && offs ? BKV_ERR_IO : BKV_ERR_NOMEM;
        goto done;
    }

    if (fwrite(MAGIC, 1, MAGIC_LEN, out) != MAGIC_LEN)
        st = BKV_ERR_IO;
    for (size_t i = 0; i < db->ix.cap && st == BKV_OK; i++) {
        const entry_t *e = &db->ix.slots[i];
        unsigned char *rec;
        if (!e->key || (st = read_record(db, e, &rec)) != BKV_OK)
            continue;
        size_t n = (size_t)record_size(e->klen, e->vlen);
        if (fwrite(rec, 1, n, out) != n)
            st = BKV_ERR_IO;
        free(rec);
        offs[i] = pos;
        pos += (long)n;
    }

    /* os dados novos precisam estar no disco antes de o nome apontar para eles */
    if (fflush(out) != 0 || plat_sync(out) != 0)
        st = st == BKV_OK ? BKV_ERR_IO : st;
    if (fclose(out) != 0)
        st = st == BKV_OK ? BKV_ERR_IO : st;
    if (st != BKV_OK) {
        remove(tmp);
        goto done;
    }

    /* o Windows não substitui um arquivo aberto */
    fclose(db->f);
    if (plat_replace(tmp, db->path) == 0) {
        for (size_t i = 0; i < db->ix.cap; i++)
            if (db->ix.slots[i].key)
                db->ix.slots[i].off = offs[i];
        db->tail = pos;
    } else {
        remove(tmp);
        st = BKV_ERR_IO;        /* o arquivo antigo continua valendo */
    }
    db->f = open_unbuffered(db->path, "r+b");
    if (!db->f)
        st = BKV_ERR_IO;

done:
    free(tmp);
    free(offs);
    return st;
}

void bkv_foreach(const bkv_t *db, bkv_iter_fn fn, void *ctx)
{
    for (size_t i = 0; i < db->ix.cap; i++) {
        const entry_t *e = &db->ix.slots[i];
        if (e->key && fn(e->key, e->klen, e->vlen, ctx) != 0)
            return;
    }
}

void bkv_stats(const bkv_t *db, bkv_stats_t *out)
{
    out->keys = db->ix.len;
    out->file_bytes = (unsigned long)db->tail;
    out->live_bytes = (unsigned long)(db->live + MAGIC_LEN);
    out->recovered = db->recovered;
}

const char *bkv_strerror(bkv_status st)
{
    switch (st) {
    case BKV_OK:          return "ok";
    case BKV_NOT_FOUND:   return "chave nao encontrada";
    case BKV_ERR_IO:      return "erro de leitura/escrita";
    case BKV_ERR_NOMEM:   return "memoria insuficiente";
    case BKV_ERR_INVALID: return "chave ou valor invalido";
    case BKV_ERR_FORMAT:  return "o arquivo nao e um banco bitkv";
    case BKV_ERR_CORRUPT: return "arquivo corrompido (checksum nao confere)";
    case BKV_ERR_FULL:    return "limite de 2 GiB atingido";
    }
    return "erro desconhecido";
}
