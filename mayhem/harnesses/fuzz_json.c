// libFuzzer harness: lavandula JSON parser (src/core/json.c) via the public json.h API —
// the same jsonParse() server.c runs on every request body, plus stringify/getters/free.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

static FILE *devnull;

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc; (void)argv;
    devnull = fopen("/dev/null", "w");
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    // jsonParse takes a NUL-terminated C string (json.h contract).
    char *s = malloc(size + 1);
    if (!s) return 0;
    memcpy(s, data, size);
    s[size] = '\0';

    JsonBuilder *b = jsonParse(s);
    if (b) {
        free(jsonStringify(b));
        (void)jsonHasKey(b, "a");
        (void)jsonGetString(b, "name");
        (void)jsonGetInteger(b, "id");
        (void)jsonGetBool(b, "ok");
        (void)jsonGetJson(b, "obj");
        if (devnull) jsonFilePrint(devnull, b);
        freeJsonBuilder(b);
    }
    free(s);
    return 0;
}
