// File-input driver: lavandula "Lavender" schema compiler (src/lavender/*): lexer, parser, AST
// print and SQL transpiler, exactly as an app's schema file is processed. The parser calls
// exit(1) on an unexpected token, so this is a file-input (AFL) target, not an in-process one.
// The transpiler writes ./output.sql into the (writable) working directory.
#include <stdio.h>

#include "lavender.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <schema-file>\n", argv[0]);
        return 2;
    }
    LavenderSchemaParser s = newSchemaParser(argv[1]);
    parseSchema(&s);
    int err = s.hadError;
    freeSchemaParser(&s);
    return err ? 1 : 0;
}
