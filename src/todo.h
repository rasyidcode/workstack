#ifndef VMA_TODO_H
#define VMA_TODO_H

#include <stdbool.h>
#include <stddef.h>

#define TODO_DATE_LEN 11
#define TODO_TITLE_LEN 1024
#define TODO_LABEL_LEN 64
#define TODO_URL_LEN 2048
#define TODO_SECTION_LEN 16

typedef struct {
    char id[25];
    char title[TODO_TITLE_LEN];
    char section[TODO_SECTION_LEN];
    char label[TODO_LABEL_LEN];
    char jira_url[TODO_URL_LEN];
    bool done;
} Task;

typedef struct {
    Task *items;
    size_t count;
} TaskList;

void task_list_clear(TaskList *list);
bool task_list_append(TaskList *list, const Task *task);

#endif
