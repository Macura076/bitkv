/* Linha de comando do bitkv. Mensagens sem acento por causa do console do Windows. */
#include "bitkv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int usage(FILE *to)
{
    fputs("uso: bitkv <arquivo> [comando]\n\n"
          "  set <chave> <valor>   grava\n"
          "  get <chave>           le\n"
          "  del <chave>           remove\n"
          "  list                  lista as chaves\n"
          "  stats                 mostra o uso de espaco\n"
          "  compact               descarta versoes antigas\n"
          "  bench [n]             mede n operacoes (o arquivo nao pode ter chaves)\n\n"
          "sem comando, abre o modo interativo\n", to);
    return to == stderr ? 2 : 0;
}

static int fail(bkv_status st)
{
    fprintf(stderr, "bitkv: %s\n", bkv_strerror(st));
    return 1;
}

static int print_key(const char *key, size_t klen, size_t vlen, void *ctx)
{
    (void)ctx;
    fwrite(key, 1, klen, stdout);
    printf("\t%lu bytes\n", (unsigned long)vlen);
    return 0;
}

static double seconds_since(clock_t start)
{
    double s = (double)(clock() - start) / CLOCKS_PER_SEC;
    return s > 0 ? s : 1e-3;
}

static int bench(bkv_t *db, long n)
{
    bkv_stats_t s;
    char key[32], val[100];
    bkv_status st = BKV_OK;

    bkv_stats(db, &s);
    if (s.keys != 0) {
        fputs("bitkv: use um arquivo novo para o bench\n", stderr);
        return 1;
    }
    memset(val, 'x', sizeof val);

    clock_t t = clock();
    for (long i = 0; i < n && st == BKV_OK; i++) {
        int k = sprintf(key, "chave:%ld", i);
        st = bkv_put(db, key, (size_t)k, val, sizeof val);
    }
    if (st != BKV_OK)
        return fail(st);
    printf("escrita: %9.0f ops/s\n", n / seconds_since(t));

    t = clock();
    for (long i = 0; i < n && st == BKV_OK; i++) {
        char *out;
        int k = sprintf(key, "chave:%ld", (i * 7919L) % n);
        st = bkv_get(db, key, (size_t)k, &out, NULL);
        free(out);
    }
    if (st != BKV_OK)
        return fail(st);
    printf("leitura: %9.0f ops/s\n", n / seconds_since(t));
    return 0;
}

static int run(bkv_t *db, int argc, char **argv)
{
    const char *cmd = argv[0];
    bkv_status st;

    if (!strcmp(cmd, "set") && argc == 3) {
        st = bkv_put(db, argv[1], strlen(argv[1]), argv[2], strlen(argv[2]));
        return st == BKV_OK ? 0 : fail(st);
    }
    if (!strcmp(cmd, "get") && argc == 2) {
        char *val;
        size_t n;
        st = bkv_get(db, argv[1], strlen(argv[1]), &val, &n);
        if (st != BKV_OK)
            return fail(st);
        fwrite(val, 1, n, stdout);
        putchar('\n');
        free(val);
        return 0;
    }
    if (!strcmp(cmd, "del") && argc == 2) {
        st = bkv_del(db, argv[1], strlen(argv[1]));
        return st == BKV_OK ? 0 : fail(st);
    }
    if (!strcmp(cmd, "list") && argc == 1) {
        bkv_foreach(db, print_key, NULL);
        return 0;
    }
    if (!strcmp(cmd, "stats") && argc == 1) {
        bkv_stats_t s;
        bkv_stats(db, &s);
        printf("chaves:       %lu\n", (unsigned long)s.keys);
        printf("arquivo:      %lu bytes\n", s.file_bytes);
        printf("recuperavel:  %lu bytes\n", s.file_bytes - s.live_bytes);
        return 0;
    }
    if (!strcmp(cmd, "compact") && argc == 1) {
        st = bkv_compact(db);
        return st == BKV_OK ? 0 : fail(st);
    }
    if (!strcmp(cmd, "bench") && argc <= 2) {
        long n = argc == 2 ? strtol(argv[1], NULL, 10) : 100000;
        if (n > 0 && n <= 200000)
            return bench(db, n);
        fputs("bitkv: n deve estar entre 1 e 200000\n", stderr);
        return 2;
    }
    return usage(stderr);
}

/* Quebra "set nome Ana Maria" em no máximo 3 partes; o valor pode ter espaços. */
static int split(char *line, char **argv)
{
    int argc = 0;
    line[strcspn(line, "\r\n")] = '\0';
    while (argc < 3) {
        line += strspn(line, " \t");
        if (!*line)
            break;
        argv[argc++] = line;
        if (argc == 3)
            break;
        line += strcspn(line, " \t");
        if (*line)
            *line++ = '\0';
    }
    return argc;
}

static int shell(bkv_t *db)
{
    static char line[64 * 1024];
    char *argv[3];

    puts("bitkv - 'help' mostra os comandos, 'exit' sai");
    for (;;) {
        fputs("> ", stdout);
        fflush(stdout);
        if (!fgets(line, sizeof line, stdin)) {
            putchar('\n');
            return 0;
        }
        if (!strchr(line, '\n') && !feof(stdin)) {
            int c;
            while ((c = getchar()) != '\n' && c != EOF)
                ;
            fputs("bitkv: linha longa demais, ignorada\n", stderr);
            continue;
        }
        int argc = split(line, argv);
        if (argc == 0)
            continue;
        if (!strcmp(argv[0], "exit") || !strcmp(argv[0], "quit"))
            return 0;
        if (!strcmp(argv[0], "help"))
            usage(stdout);
        else
            run(db, argc, argv);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return usage(stderr);
    if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))
        return usage(stdout);

    bkv_t *db;
    bkv_status st = bkv_open(argv[1], &db);
    if (st != BKV_OK)
        return fail(st);

    bkv_stats_t s;
    bkv_stats(db, &s);
    if (s.recovered)
        fprintf(stderr, "bitkv: escrita interrompida, %lu bytes descartados\n",
                s.recovered);

    int rc = argc == 2 ? shell(db) : run(db, argc - 2, argv + 2);
    st = bkv_close(db);
    return st == BKV_OK ? rc : fail(st);
}
