// libFuzzer harness: lavandula base64Encode (src/http/base64.c), used by addBasicCredentials.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "base64.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char *s = malloc(size + 1);   // base64.h takes NUL-terminated strings
    if (!s) return 0;
    memcpy(s, data, size);
    s[size] = '\0';
    free(base64Encode(s));
    free(s);
    return 0;
}
