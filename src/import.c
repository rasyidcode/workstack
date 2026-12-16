#include "import.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *
trim(char *text)
{
    while (isspace((unsigned char)*text)) {
        text++;
    }
    size_t length = strlen(text);
    while (length > 0 && isspace((unsigned char)text[length - 1])) {
        text[--length] = '\0';
    }
    return text;
}

static bool
date_from_filename(const char *filename, char date[TODO_DATE_LEN])
{
    if (strlen(filename) != 16 || strncmp(filename, "todo-", 5) != 0
        || strcmp(filename + 13, ".md") != 0) {
        return false;
    }
    for (size_t i = 5; i < 13; i++) {
        if (!isdigit((unsigned char)filename[i])) {
            return false;
        }
    }
    int year = (filename[5] - '0') * 1000 + (filename[6] - '0') * 100
        + (filename[7] - '0') * 10 + filename[8] - '0';
    int month = (filename[9] - '0') * 10 + filename[10] - '0';
    int day = (filename[11] - '0') * 10 + filename[12] - '0';
    if (year < 1970 || month < 1 || month > 12) {
        return false;
    }
    const int month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int maximum_day = month_days[month - 1];
    bool leap_year = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (month == 2 && leap_year) {
        maximum_day++;
    }
    if (day < 1 || day > maximum_day) {
        return false;
    }
    snprintf(date, TODO_DATE_LEN, "%.4s-%.2s-%.2s",
             filename + 5, filename + 9, filename + 11);
    return true;
}

static bool
copy_checked(char *destination, size_t destination_size,
             const char *source, size_t source_length)
{
    if (source_length >= destination_size) {
        return false;
    }
    memcpy(destination, source, source_length);
    destination[source_length] = '\0';
    return true;
}

static bool
append_suffix(char *title, size_t title_size, const char *suffix)
{
    size_t title_length = strlen(title);
    size_t suffix_length = strlen(suffix);
    if (suffix_length == 0) {
        return true;
    }
    if (title_length + 1 + suffix_length >= title_size) {
        return false;
    }
    title[title_length++] = ' ';
    memcpy(title + title_length, suffix, suffix_length + 1);
    return true;
}

static int
parse_task_line(char *line, const char *section, Task *task)
{
    char *text = trim(line);
    if (text[0] != '-' || !isspace((unsigned char)text[1])) {
        return 0;
    }
    text = trim(text + 1);
    if (text[0] != '[') {
        return 0;
    }
    if ((text[1] != ' ' && text[1] != 'x' && text[1] != 'X')
        || text[2] != ']') {
        return -1;
    }
    if (section[0] == '\0') {
        return -1;
    }

    memset(task, 0, sizeof(*task));
    task->done = text[1] == 'x' || text[1] == 'X';
    snprintf(task->section, sizeof(task->section), "%s", section);
    text = trim(text + 3);

    if (strncmp(text, "**", 2) == 0) {
        char *end = strstr(text + 2, "**");
        if (end != NULL && end > text + 2) {
            if (!copy_checked(task->label, sizeof(task->label),
                              text + 2, (size_t)(end - (text + 2)))) {
                return -1;
            }
            text = trim(end + 2);
        }
    }

    if (text[0] == '[') {
        char *link_separator = strstr(text + 1, "](");
        if (link_separator != NULL) {
            char *url_end = strchr(link_separator + 2, ')');
            if (url_end == NULL
                || !copy_checked(task->title, sizeof(task->title),
                                 text + 1, (size_t)(link_separator - text - 1))
                || !copy_checked(task->jira_url, sizeof(task->jira_url),
                                 link_separator + 2,
                                 (size_t)(url_end - (link_separator + 2)))) {
                return -1;
            }
            char *suffix = trim(url_end + 1);
            if (!append_suffix(task->title, sizeof(task->title), suffix)) {
                return -1;
            }
        } else if (!copy_checked(task->title, sizeof(task->title), text, strlen(text))) {
            return -1;
        }
    } else if (!copy_checked(task->title, sizeof(task->title), text, strlen(text))) {
        return -1;
    }

    return task->title[0] == '\0' ? -1 : 1;
}

static int
import_file(TodoStore *store, const char *directory, const char *filename,
            const char *date, bool *inserted)
{
    char path[4096];
    if (snprintf(path, sizeof(path), "%s/%s", directory, filename)
        >= (int)sizeof(path)) {
        fprintf(stderr, "%s: path is too long\n", filename);
        return -1;
    }
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        perror(path);
        return -1;
    }

    TaskList list = {0};
    char section[TODO_SECTION_LEN] = "Progress";
    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    size_t line_number = 0;
    bool ok = true;
    while ((length = getline(&line, &capacity, file)) >= 0) {
        (void)length;
        line_number++;
        char *text = trim(line);
        if (strncmp(text, "## ", 3) == 0) {
            char *heading = trim(text + 3);
            if (strcmp(heading, "Monitor") == 0 || strcmp(heading, "Progress") == 0) {
                snprintf(section, sizeof(section), "%s", heading);
            } else {
                section[0] = '\0';
            }
            continue;
        }
        Task task;
        int parsed = parse_task_line(text, section, &task);
        if (parsed < 0) {
            fprintf(stderr, "%s:%zu: could not parse checked task line\n",
                    path, line_number);
            ok = false;
            break;
        }
        if (parsed > 0 && !task_list_append(&list, &task)) {
            fprintf(stderr, "%s:%zu: not enough memory to parse task\n",
                    path, line_number);
            ok = false;
            break;
        }
    }
    if (ferror(file)) {
        fprintf(stderr, "%s: read failed\n", path);
        ok = false;
    }
    free(line);
    fclose(file);
    if (!ok) {
        task_list_clear(&list);
        return -1;
    }

    char error[512] = {0};
    if (!store_import_day(store, date, &list, inserted, error, sizeof(error))) {
        fprintf(stderr, "%s: import failed: %s\n", path, error);
        task_list_clear(&list);
        return -1;
    }
    task_list_clear(&list);
    return 0;
}

int
import_markdown_directory(TodoStore *store, const char *path, ImportResult *result)
{
    memset(result, 0, sizeof(*result));
    DIR *directory = opendir(path);
    if (directory == NULL) {
        perror(path);
        return 1;
    }

    struct dirent *entry;
    int exit_code = 0;
    while ((entry = readdir(directory)) != NULL) {
        char date[TODO_DATE_LEN];
        if (!date_from_filename(entry->d_name, date)) {
            continue;
        }
        result->files_seen++;
        bool inserted = false;
        if (import_file(store, path, entry->d_name, date, &inserted) != 0) {
            exit_code = 1;
            continue;
        }
        if (inserted) {
            result->days_imported++;
        } else {
            result->days_skipped++;
        }
    }
    closedir(directory);

    if (result->files_seen == 0) {
        fprintf(stderr, "No todo-YYYYMMDD.md files found in %s\n", path);
        return 1;
    }
    return exit_code;
}
