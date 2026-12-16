// libFuzzer harness: lavandula .env loader (src/core/dotenv.c). dotenv() takes a file PATH
// (readFile inside), so each input is written to a private scratch file under $TMPDIR.
// The library's global key/value map is freed with dotenvClean() after every input and fully
// re-initialised by the next dotenv() call (the file is always readable), so no state carries over.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "dotenv.h"

static char path[4096];

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc; (void)argv;
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(path, sizeof(path), "%s/fuzz_dotenv.XXXXXX", tmp);
    int fd = mkstemp(path);
    if (fd < 0) { perror("mkstemp"); abort(); }
    close(fd);
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) abort();
    if (size && fwrite(data, 1, size, f) != size) abort();
    fclose(f);

    dotenv(path);
    (void)env("A");
    (void)env("DATABASE_URL");
    dotenvClean();
    return 0;
}
