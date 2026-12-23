# bitkv

Banco de dados chave-valor embutido, escrito em C e sem dependências. Os dados
ficam em um único arquivo, que resiste a quedas no meio de uma escrita e
detecta corrupção.

```console
$ ./bitkv dados.bkv set nome Ana
$ ./bitkv dados.bkv get nome
Ana
$ ./bitkv dados.bkv set nome Bia
$ ./bitkv dados.bkv stats
chaves:       1
arquivo:      54 bytes
recuperavel:  23 bytes
$ ./bitkv dados.bkv compact
```

Sem comando (`./bitkv dados.bkv`), abre um modo interativo.

## Compilar

Precisa de GCC ou Clang e Make.

```sh
make          # gera ./bitkv
make test     # roda os testes
make sanitize # testes com AddressSanitizer e UBSan (Linux/macOS)
```

No Windows com MinGW, use `mingw32-make CC=gcc` e `mingw32-make CC=gcc test`.

## Usar em outro programa

Copie `include/` e `src/` (menos `src/main.c`) para o seu projeto.

```c
#include "bitkv.h"

bkv_t *db;
if (bkv_open("dados.bkv", &db) != BKV_OK)
    return 1;

bkv_put(db, "nome", 4, "Ana", 3);

char *valor;
size_t tamanho;
if (bkv_get(db, "nome", 4, &valor, &tamanho) == BKV_OK) {
    printf("%s\n", valor);
    free(valor);
}

bkv_close(db);
```

A API completa está comentada em [`include/bitkv.h`](include/bitkv.h).

## Como funciona

O desenho segue a ideia do [Bitcask](https://riak.com/assets/bitcask-intro.pdf):
o arquivo é um log que só cresce pelo fim, e uma tabela hash em memória guarda
a posição do valor mais recente de cada chave.

```
arquivo:  [set nome=Ana] [set idade=30] [set nome=Bia] [del idade]
                                              ▲
memória:  nome ───────────────────────────────┘
```

- **Escrita:** acrescenta um registro ao fim do arquivo e atualiza a tabela.
- **Leitura:** uma busca na tabela e uma leitura no arquivo.
- **Remoção:** grava um registro especial, a "lápide".
- **Abertura:** relê o log do início ao fim para montar a tabela.
- **Compactação:** copia só os dados vivos para um arquivo novo e o troca pelo
  antigo de forma atômica. Se algo falhar antes da troca, o antigo continua lá.

Formato de cada registro:

| crc do cabeçalho | tam. da chave | tam. do valor | crc dos dados | chave | valor |
|:---:|:---:|:---:|:---:|:---:|:---:|
| 4 bytes | 4 bytes | 4 bytes | 4 bytes | até 1 KiB | até 16 MiB |

### Queda ou corrupção?

Os dois casos são tratados de forma diferente:

- **Registro incompleto no fim:** a escrita foi interrompida. O pedaço é
  descartado e o banco abre normalmente.
- **Registro completo com CRC errado:** o dado foi alterado. O banco se recusa a
  abrir e não mexe no arquivo, para não apagar nada em silêncio.

O CRC separado do cabeçalho permite essa distinção: sem ele, um tamanho
corrompido no meio do arquivo pareceria um registro incompleto.

## Testes

Além dos casos comuns, os testes:

- cortam o arquivo em **cada byte possível** e conferem que tudo o que foi
  gravado antes do corte continua lá;
- invertem **cada byte** do arquivo e conferem que o erro é sempre detectado;
- fazem 20 mil operações aleatórias, com compactações e reaberturas, e comparam
  o resultado com um modelo simples em memória.

## Limitações

- Um processo e uma thread por vez; não há trava de arquivo.
- Todas as chaves precisam caber na memória. Os valores ficam no disco.
- O arquivo pode ter até 2 GiB.
- `bkv_put` sobrevive à queda do programa. Para garantir o dado contra falta de
  energia, chame `bkv_sync` (`bkv_close` já faz isso).

## Licença

[MIT](LICENSE)
