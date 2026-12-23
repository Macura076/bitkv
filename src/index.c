#include "index.h"

#include <stdlib.h>
#include <string.h>

/* FNV-1a, 32 bits */
static uint32_t hash_bytes(const void *data, size_t n)
{
    const unsigned char *p = data;
    uint32_t h = 2166136261u;
    while (n--) {
        h ^= *p++;
        h *= 16777619u;
    }
    return h;
}

void index_free(index_t *ix)
{
    for (size_t i = 0; i < ix->cap; i++)
        free(ix->slots[i].key);
    free(ix->slots);
    memset(ix, 0, sizeof *ix);
}

entry_t *index_find(const index_t *ix, const void *key, uint32_t klen)
{
    if (ix->cap == 0)
        return NULL;

    uint32_t h = hash_bytes(key, klen);
    size_t mask = ix->cap - 1;
    for (size_t i = h & mask; ix->slots[i].key; i = (i + 1) & mask) {
        entry_t *e = &ix->slots[i];
        if (e->hash == h && e->klen == klen && memcmp(e->key, key, klen) == 0)
            return e;
    }
    return NULL;
}

static void place(entry_t *slots, size_t cap, entry_t e)
{
    size_t i = e.hash & (cap - 1);
    while (slots[i].key)
        i = (i + 1) & (cap - 1);
    slots[i] = e;
}

int index_reserve(index_t *ix)
{
    /* mantém a ocupação em no máximo 70% */
    if ((ix->len + 1) * 10 <= ix->cap * 7)
        return 1;

    size_t cap = ix->cap ? ix->cap * 2 : 16;
    entry_t *slots = calloc(cap, sizeof *slots);
    if (!slots)
        return 0;
    for (size_t i = 0; i < ix->cap; i++)
        if (ix->slots[i].key)
            place(slots, cap, ix->slots[i]);
    free(ix->slots);
    ix->slots = slots;
    ix->cap = cap;
    return 1;
}

void index_insert(index_t *ix, char *key, uint32_t klen, uint32_t vlen, long off)
{
    entry_t e = { key, klen, vlen, hash_bytes(key, klen), off };
    place(ix->slots, ix->cap, e);
    ix->len++;
}

/* Remoção com deslocamento: em vez de deixar uma lápide, puxa para trás as
 * entradas seguintes que ficariam inalcançáveis por causa do buraco. */
void index_remove(index_t *ix, entry_t *e)
{
    size_t mask = ix->cap - 1;
    size_t hole = (size_t)(e - ix->slots);

    free(e->key);
    for (size_t i = (hole + 1) & mask; ix->slots[i].key; i = (i + 1) & mask) {
        size_t home = ix->slots[i].hash & mask;
        if (((i - home) & mask) >= ((i - hole) & mask)) {
            ix->slots[hole] = ix->slots[i];
            hole = i;
        }
    }
    memset(&ix->slots[hole], 0, sizeof ix->slots[hole]);
    ix->len--;
}
