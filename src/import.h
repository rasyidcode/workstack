#ifndef VMA_TODO_IMPORT_H
#define VMA_TODO_IMPORT_H

#include "store.h"

#include <stddef.h>

typedef struct {
    size_t files_seen;
    size_t days_imported;
    size_t days_skipped;
} ImportResult;

int import_markdown_directory(TodoStore *store, const char *path,
                              ImportResult *result);

#endif
