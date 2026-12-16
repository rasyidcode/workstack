#include "import.h"
#include "store.h"
#include "ui.h"

#include <stdio.h>
#include <string.h>

static void
print_usage(const char *program)
{
    printf("Usage:\n"
           "  %s                 Open the interactive daily todo list\n"
           "  %s --import DIR    Import dated todo-YYYYMMDD.md files from DIR\n"
           "  %s --help          Show this help\n",
           program, program, program);
}

int
main(int argc, char **argv)
{
    if (argc == 2 && (strcmp(argv[1], "--help") == 0
                      || strcmp(argv[1], "-h") == 0)) {
        print_usage(argv[0]);
        return 0;
    }
    bool importing = argc == 3 && strcmp(argv[1], "--import") == 0;
    if (argc != 1 && !importing) {
        print_usage(argv[0]);
        return 2;
    }

    TodoStore store;
    char error[512] = {0};
    if (!store_open(&store, error, sizeof(error))) {
        fprintf(stderr, "Could not connect to MongoDB: %s\n", error);
        return 1;
    }

    int result = 0;
    if (importing) {
        ImportResult import_result;
        result = import_markdown_directory(&store, argv[2], &import_result);
        printf("Markdown import: %zu files, %zu days imported, %zu existing days skipped.\n",
               import_result.files_seen, import_result.days_imported,
               import_result.days_skipped);
    } else {
        result = todo_ui_run(&store);
    }
    store_close(&store);
    return result;
}
