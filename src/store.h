#ifndef VMA_TODO_STORE_H
#define VMA_TODO_STORE_H

#include "todo.h"

#include <mongoc/mongoc.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    mongoc_client_t *client;
    mongoc_collection_t *lists;
} TodoStore;

bool store_open(TodoStore *store, char *error, size_t error_size);
void store_close(TodoStore *store);
bool store_load_day(TodoStore *store, const char *date, TaskList *list,
                    bool *exists, char *error, size_t error_size);
bool store_ensure_day(TodoStore *store, const char *date,
                      char *error, size_t error_size);
bool store_add_task(TodoStore *store, const char *date, Task *task,
                    char *error, size_t error_size);
bool store_update_task(TodoStore *store, const char *date, const Task *task,
                       char *error, size_t error_size);
bool store_toggle_task(TodoStore *store, const char *date, const Task *task,
                       char *error, size_t error_size);
bool store_delete_task(TodoStore *store, const char *date, const char *task_id,
                       char *error, size_t error_size);
bool store_move_task(TodoStore *store, const char *source_date,
                     const char *destination_date, const Task *task,
                     char *error, size_t error_size);
bool store_swap_tasks(TodoStore *store, const char *date, const char *first_id,
                      const char *second_id, const char *section,
                      char *error, size_t error_size);
bool store_import_day(TodoStore *store, const char *date, const TaskList *list,
                      bool *inserted, char *error, size_t error_size);

#endif
