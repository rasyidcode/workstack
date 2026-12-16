#include "store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void
task_list_clear(TaskList *list)
{
    free(list->items);
    list->items = NULL;
    list->count = 0;
}

bool
task_list_append(TaskList *list, const Task *task)
{
    Task *items = realloc(list->items, (list->count + 1) * sizeof(*items));
    if (items == NULL) {
        return false;
    }
    list->items = items;
    list->items[list->count++] = *task;
    return true;
}

static void
set_error(char *error, size_t error_size, const char *message)
{
    if (error_size > 0) {
        snprintf(error, error_size, "%s", message);
    }
}

static void
set_bson_error(char *destination, size_t destination_size,
               const bson_error_t *error)
{
    if (destination_size > 0) {
        snprintf(destination, destination_size, "%s", error->message);
    }
}

static bool
reply_has_match(const bson_t *reply)
{
    bson_iter_t iter;
    if (!bson_iter_init_find(&iter, reply, "matchedCount")) {
        return false;
    }
    if (BSON_ITER_HOLDS_INT32(&iter)) {
        return bson_iter_int32(&iter) > 0;
    }
    if (BSON_ITER_HOLDS_INT64(&iter)) {
        return bson_iter_int64(&iter) > 0;
    }
    return false;
}

static void
copy_string_field(const bson_t *document, const char *key,
                  char *destination, size_t destination_size)
{
    bson_iter_t iter;
    if (destination_size == 0) {
        return;
    }
    destination[0] = '\0';
    if (bson_iter_init_find(&iter, document, key) && BSON_ITER_HOLDS_UTF8(&iter)) {
        uint32_t length = 0;
        const char *value = bson_iter_utf8(&iter, &length);
        size_t copy_length = length < destination_size - 1
            ? length : destination_size - 1;
        memcpy(destination, value, copy_length);
        destination[copy_length] = '\0';
    }
}

static void
task_from_bson(const bson_t *document, Task *task)
{
    memset(task, 0, sizeof(*task));
    copy_string_field(document, "id", task->id, sizeof(task->id));
    copy_string_field(document, "title", task->title, sizeof(task->title));
    copy_string_field(document, "section", task->section, sizeof(task->section));
    copy_string_field(document, "label", task->label, sizeof(task->label));
    copy_string_field(document, "jira_url", task->jira_url, sizeof(task->jira_url));

    bson_iter_t iter;
    if (bson_iter_init_find(&iter, document, "done") && BSON_ITER_HOLDS_BOOL(&iter)) {
        task->done = bson_iter_bool(&iter);
    }
}

static bool
append_task_document(bson_t *array, const char *key, Task *task)
{
    bson_t child;
    bson_oid_t oid;

    if (task->id[0] == '\0') {
        bson_oid_init(&oid, NULL);
        bson_oid_to_string(&oid, task->id);
    }
    if (task->section[0] == '\0') {
        snprintf(task->section, sizeof(task->section), "Progress");
    }
    if (!bson_append_document_begin(array, key, -1, &child)) {
        return false;
    }
    BSON_APPEND_UTF8(&child, "id", task->id);
    BSON_APPEND_UTF8(&child, "title", task->title);
    BSON_APPEND_UTF8(&child, "section", task->section);
    BSON_APPEND_BOOL(&child, "done", task->done);
    BSON_APPEND_UTF8(&child, "label", task->label);
    BSON_APPEND_UTF8(&child, "jira_url", task->jira_url);
    return bson_append_document_end(array, &child);
}

static bool
append_task_array(bson_t *document, const TaskList *list)
{
    bson_t array;
    if (!bson_append_array_begin(document, "tasks", -1, &array)) {
        return false;
    }
    for (size_t i = 0; i < list->count; i++) {
        char key[24];
        snprintf(key, sizeof(key), "%zu", i);
        Task task = list->items[i];
        if (!append_task_document(&array, key, &task)) {
            bson_append_array_end(document, &array);
            return false;
        }
    }
    return bson_append_array_end(document, &array);
}

static bool
parse_tasks(const bson_t *document, TaskList *list)
{
    bson_iter_t iter;
    if (!bson_iter_init_find(&iter, document, "tasks") || !BSON_ITER_HOLDS_ARRAY(&iter)) {
        return true;
    }

    bson_iter_t child;
    if (!bson_iter_recurse(&iter, &child)) {
        return true;
    }
    while (bson_iter_next(&child)) {
        const uint8_t *data = NULL;
        uint32_t length = 0;
        bson_t task_document;
        if (!BSON_ITER_HOLDS_DOCUMENT(&child)) {
            continue;
        }
        bson_iter_document(&child, &length, &data);
        if (!bson_init_static(&task_document, data, length)) {
            continue;
        }
        Task task;
        task_from_bson(&task_document, &task);
        if (!task_list_append(list, &task)) {
            return false;
        }
    }
    return true;
}

static bool
insert_day(TodoStore *store, const char *date, TaskList *list,
           bool *inserted, char *error, size_t error_size)
{
    bson_t document = BSON_INITIALIZER;
    BSON_APPEND_UTF8(&document, "_id", date);
    BSON_APPEND_UTF8(&document, "date", date);
    if (!append_task_array(&document, list)) {
        bson_destroy(&document);
        set_error(error, error_size, "Could not serialize the daily task list.");
        return false;
    }

    bson_error_t bson_error;
    bool ok = mongoc_collection_insert_one(store->lists, &document, NULL, NULL, &bson_error);
    bson_destroy(&document);
    if (ok) {
        *inserted = true;
        return true;
    }
    if (bson_error.code == 11000 || bson_error.code == 11001) {
        *inserted = false;
        return true;
    }
    set_bson_error(error, error_size, &bson_error);
    return false;
}

static bool
load_latest_before(TodoStore *store, const char *date, TaskList *list,
                   char latest_date[TODO_DATE_LEN], bool *exists,
                   char *error, size_t error_size)
{
    bson_t filter = BSON_INITIALIZER;
    bson_t id_filter;
    bson_t options = BSON_INITIALIZER;
    bson_t sort;
    BSON_APPEND_DOCUMENT_BEGIN(&filter, "_id", &id_filter);
    BSON_APPEND_UTF8(&id_filter, "$lt", date);
    bson_append_document_end(&filter, &id_filter);
    BSON_APPEND_DOCUMENT_BEGIN(&options, "sort", &sort);
    BSON_APPEND_INT32(&sort, "_id", -1);
    bson_append_document_end(&options, &sort);
    BSON_APPEND_INT64(&options, "limit", 1);

    mongoc_cursor_t *cursor =
        mongoc_collection_find_with_opts(store->lists, &filter, &options, NULL);
    bson_destroy(&filter);
    bson_destroy(&options);
    if (cursor == NULL) {
        set_error(error, error_size, "Could not query prior daily lists.");
        return false;
    }

    const bson_t *document = NULL;
    *exists = false;
    if (mongoc_cursor_next(cursor, &document)) {
        *exists = true;
        copy_string_field(document, "_id", latest_date, TODO_DATE_LEN);
        if (!parse_tasks(document, list)) {
            mongoc_cursor_destroy(cursor);
            set_error(error, error_size, "Not enough memory to load prior tasks.");
            return false;
        }
    }
    bson_error_t bson_error;
    bool cursor_ok = !mongoc_cursor_error(cursor, &bson_error);
    mongoc_cursor_destroy(cursor);
    if (!cursor_ok) {
        set_bson_error(error, error_size, &bson_error);
        return false;
    }
    return true;
}

bool
store_open(TodoStore *store, char *error, size_t error_size)
{
    memset(store, 0, sizeof(*store));
    mongoc_init();
    const char *uri = getenv("MONGODB_URI");
    if (uri == NULL || uri[0] == '\0') {
        uri = "mongodb://mongo:27017";
    }
    const char *database = getenv("MONGODB_DATABASE");
    if (database == NULL || database[0] == '\0') {
        database = "vma_todo";
    }

    bson_error_t bson_error;
    mongoc_uri_t *parsed_uri = mongoc_uri_new_with_error(uri, &bson_error);
    if (parsed_uri == NULL) {
        set_bson_error(error, error_size, &bson_error);
        mongoc_cleanup();
        return false;
    }
    store->client = mongoc_client_new_from_uri(parsed_uri);
    mongoc_uri_destroy(parsed_uri);
    if (store->client == NULL) {
        set_error(error, error_size, "Could not create MongoDB client.");
        mongoc_cleanup();
        return false;
    }
    store->lists = mongoc_client_get_collection(store->client, database, "daily_lists");
    if (store->lists == NULL) {
        set_error(error, error_size, "Could not access the daily_lists collection.");
        mongoc_client_destroy(store->client);
        store->client = NULL;
        mongoc_cleanup();
        return false;
    }

    mongoc_client_set_appname(store->client, "Workstack");
    bson_t ping = BSON_INITIALIZER;
    bson_t reply = BSON_INITIALIZER;
    BSON_APPEND_INT32(&ping, "ping", 1);
    bool ping_ok = mongoc_client_command_simple(store->client, "admin", &ping,
                                                NULL, &reply, &bson_error);
    bson_destroy(&ping);
    bson_destroy(&reply);
    if (!ping_ok) {
        set_bson_error(error, error_size, &bson_error);
        store_close(store);
        return false;
    }
    return true;
}

void
store_close(TodoStore *store)
{
    if (store->lists != NULL) {
        mongoc_collection_destroy(store->lists);
        store->lists = NULL;
    }
    if (store->client != NULL) {
        mongoc_client_destroy(store->client);
        store->client = NULL;
    }
    mongoc_cleanup();
}

bool
store_load_day(TodoStore *store, const char *date, TaskList *list,
               bool *exists, char *error, size_t error_size)
{
    task_list_clear(list);
    bson_t filter = BSON_INITIALIZER;
    BSON_APPEND_UTF8(&filter, "_id", date);
    mongoc_cursor_t *cursor =
        mongoc_collection_find_with_opts(store->lists, &filter, NULL, NULL);
    bson_destroy(&filter);
    if (cursor == NULL) {
        set_error(error, error_size, "Could not query the daily task list.");
        return false;
    }

    const bson_t *document = NULL;
    *exists = false;
    bool ok = true;
    if (mongoc_cursor_next(cursor, &document)) {
        *exists = true;
        ok = parse_tasks(document, list);
        if (!ok) {
            set_error(error, error_size, "Not enough memory to load daily tasks.");
        }
    }
    bson_error_t bson_error;
    bool cursor_ok = !mongoc_cursor_error(cursor, &bson_error);
    mongoc_cursor_destroy(cursor);
    if (!cursor_ok) {
        set_bson_error(error, error_size, &bson_error);
        return false;
    }
    return ok;
}

bool
store_ensure_day(TodoStore *store, const char *date, char *error, size_t error_size)
{
    TaskList existing = {0};
    bool exists = false;
    if (!store_load_day(store, date, &existing, &exists, error, error_size)) {
        task_list_clear(&existing);
        return false;
    }
    task_list_clear(&existing);
    if (exists) {
        return true;
    }

    TaskList previous = {0};
    char previous_date[TODO_DATE_LEN] = {0};
    bool has_previous = false;
    if (!load_latest_before(store, date, &previous, previous_date, &has_previous,
                            error, error_size)) {
        task_list_clear(&previous);
        return false;
    }

    TaskList pending = {0};
    if (has_previous) {
        for (size_t i = 0; i < previous.count; i++) {
            if (previous.items[i].done) {
                continue;
            }
            Task carried = previous.items[i];
            carried.id[0] = '\0';
            carried.done = false;
            if (!task_list_append(&pending, &carried)) {
                task_list_clear(&previous);
                task_list_clear(&pending);
                set_error(error, error_size, "Not enough memory to carry tasks forward.");
                return false;
            }
        }
    }
    task_list_clear(&previous);
    bool inserted = false;
    bool ok = insert_day(store, date, &pending, &inserted, error, error_size);
    task_list_clear(&pending);
    return ok;
}

static bool
ensure_empty_day(TodoStore *store, const char *date, char *error, size_t error_size)
{
    TaskList list = {0};
    bool inserted = false;
    bool ok = insert_day(store, date, &list, &inserted, error, error_size);
    return ok;
}

bool
store_add_task(TodoStore *store, const char *date, Task *task,
               char *error, size_t error_size)
{
    if (!ensure_empty_day(store, date, error, error_size)) {
        return false;
    }
    bson_oid_t oid;
    bson_oid_init(&oid, NULL);
    bson_oid_to_string(&oid, task->id);

    bson_t filter = BSON_INITIALIZER;
    BSON_APPEND_UTF8(&filter, "_id", date);
    bson_t update = BSON_INITIALIZER;
    bson_t push;
    bson_t task_document;
    BSON_APPEND_DOCUMENT_BEGIN(&update, "$push", &push);
    BSON_APPEND_DOCUMENT_BEGIN(&push, "tasks", &task_document);
    BSON_APPEND_UTF8(&task_document, "id", task->id);
    BSON_APPEND_UTF8(&task_document, "title", task->title);
    BSON_APPEND_UTF8(&task_document, "section", task->section);
    BSON_APPEND_BOOL(&task_document, "done", task->done);
    BSON_APPEND_UTF8(&task_document, "label", task->label);
    BSON_APPEND_UTF8(&task_document, "jira_url", task->jira_url);
    bson_append_document_end(&push, &task_document);
    bson_append_document_end(&update, &push);

    bson_t reply;
    bson_error_t bson_error;
    bool ok = mongoc_collection_update_one(store->lists, &filter, &update,
                                           NULL, &reply, &bson_error);
    bson_destroy(&filter);
    bson_destroy(&update);
    if (!ok) {
        set_bson_error(error, error_size, &bson_error);
        bson_destroy(&reply);
        return false;
    }
    bool found = reply_has_match(&reply);
    bson_destroy(&reply);
    if (!found) {
        set_error(error, error_size, "Could not add task to the daily list.");
        return false;
    }
    return true;
}

static bool
update_field(TodoStore *store, const char *date, const Task *task,
             const char *field, const char *value, bool is_boolean,
             bool boolean_value, char *error, size_t error_size)
{
    bson_t filter = BSON_INITIALIZER;
    BSON_APPEND_UTF8(&filter, "_id", date);
    BSON_APPEND_UTF8(&filter, "tasks.id", task->id);

    char path[64];
    snprintf(path, sizeof(path), "tasks.$.%s", field);
    bson_t update = BSON_INITIALIZER;
    bson_t set;
    BSON_APPEND_DOCUMENT_BEGIN(&update, "$set", &set);
    if (is_boolean) {
        BSON_APPEND_BOOL(&set, path, boolean_value);
    } else {
        BSON_APPEND_UTF8(&set, path, value);
    }
    bson_append_document_end(&update, &set);

    bson_t reply;
    bson_error_t bson_error;
    bool ok = mongoc_collection_update_one(store->lists, &filter, &update,
                                           NULL, &reply, &bson_error);
    bson_destroy(&filter);
    bson_destroy(&update);
    if (!ok) {
        set_bson_error(error, error_size, &bson_error);
        bson_destroy(&reply);
        return false;
    }
    bool found = reply_has_match(&reply);
    bson_destroy(&reply);
    if (!found) {
        set_error(error, error_size, "The selected task no longer exists.");
        return false;
    }
    return true;
}

bool
store_update_task(TodoStore *store, const char *date, const Task *task,
                  char *error, size_t error_size)
{
    bson_t filter = BSON_INITIALIZER;
    BSON_APPEND_UTF8(&filter, "_id", date);
    BSON_APPEND_UTF8(&filter, "tasks.id", task->id);

    bson_t update = BSON_INITIALIZER;
    bson_t set;
    BSON_APPEND_DOCUMENT_BEGIN(&update, "$set", &set);
    BSON_APPEND_UTF8(&set, "tasks.$.title", task->title);
    BSON_APPEND_UTF8(&set, "tasks.$.section", task->section);
    BSON_APPEND_UTF8(&set, "tasks.$.label", task->label);
    BSON_APPEND_UTF8(&set, "tasks.$.jira_url", task->jira_url);
    bson_append_document_end(&update, &set);

    bson_t reply;
    bson_error_t bson_error;
    bool ok = mongoc_collection_update_one(store->lists, &filter, &update,
                                           NULL, &reply, &bson_error);
    bson_destroy(&filter);
    bson_destroy(&update);
    if (!ok) {
        set_bson_error(error, error_size, &bson_error);
        bson_destroy(&reply);
        return false;
    }
    bool found = reply_has_match(&reply);
    bson_destroy(&reply);
    if (!found) {
        set_error(error, error_size, "The selected task no longer exists.");
        return false;
    }
    return true;
}

bool
store_toggle_task(TodoStore *store, const char *date, const Task *task,
                  char *error, size_t error_size)
{
    return update_field(store, date, task, "done", NULL, true, !task->done,
                        error, error_size);
}

bool
store_delete_task(TodoStore *store, const char *date, const char *task_id,
                  char *error, size_t error_size)
{
    bson_t filter = BSON_INITIALIZER;
    BSON_APPEND_UTF8(&filter, "_id", date);
    BSON_APPEND_UTF8(&filter, "tasks.id", task_id);

    bson_t update = BSON_INITIALIZER;
    bson_t pull;
    BSON_APPEND_DOCUMENT_BEGIN(&update, "$pull", &pull);
    bson_t task_id_filter;
    BSON_APPEND_DOCUMENT_BEGIN(&pull, "tasks", &task_id_filter);
    BSON_APPEND_UTF8(&task_id_filter, "id", task_id);
    bson_append_document_end(&pull, &task_id_filter);
    bson_append_document_end(&update, &pull);

    bson_t reply;
    bson_error_t bson_error;
    bool ok = mongoc_collection_update_one(store->lists, &filter, &update,
                                           NULL, &reply, &bson_error);
    bson_destroy(&filter);
    bson_destroy(&update);
    if (!ok) {
        set_bson_error(error, error_size, &bson_error);
        bson_destroy(&reply);
        return false;
    }
    bool found = reply_has_match(&reply);
    bson_destroy(&reply);
    if (!found) {
        set_error(error, error_size, "The selected task no longer exists.");
        return false;
    }
    return true;
}

bool
store_swap_tasks(TodoStore *store, const char *date, const char *first_id,
                 const char *second_id, const char *section,
                 char *error, size_t error_size)
{
    bson_t query = BSON_INITIALIZER;
    BSON_APPEND_UTF8(&query, "_id", date);
    mongoc_cursor_t *cursor =
        mongoc_collection_find_with_opts(store->lists, &query, NULL, NULL);
    bson_destroy(&query);
    if (cursor == NULL) {
        set_error(error, error_size, "Could not load tasks for reordering.");
        return false;
    }

    const bson_t *document;
    bson_iter_t tasks, iter, first, second;
    bool found_first = false, found_second = false, between = false;
    bool adjacent = true;
    bson_error_t bson_error;
    if (!mongoc_cursor_next(cursor, &document)) {
        if (mongoc_cursor_error(cursor, &bson_error)) {
            set_bson_error(error, error_size, &bson_error);
        } else {
            set_error(error, error_size, "The daily list no longer exists.");
        }
        mongoc_cursor_destroy(cursor);
        return false;
    }
    if (!bson_iter_init_find(&tasks, document, "tasks")
        || !BSON_ITER_HOLDS_ARRAY(&tasks) || !bson_iter_recurse(&tasks, &iter)) {
        set_error(error, error_size, "The daily task list is invalid.");
        mongoc_cursor_destroy(cursor);
        return false;
    }

    while (bson_iter_next(&iter)) {
        const uint8_t *data;
        uint32_t length;
        bson_t task;
        char id[25], current_section[TODO_SECTION_LEN];
        if (!BSON_ITER_HOLDS_DOCUMENT(&iter)) {
            continue;
        }
        bson_iter_document(&iter, &length, &data);
        if (!bson_init_static(&task, data, length)) {
            continue;
        }
        copy_string_field(&task, "id", id, sizeof(id));
        copy_string_field(&task, "section", current_section, sizeof(current_section));
        if (strcmp(current_section, section) != 0) {
            continue;
        }
        if (strcmp(id, first_id) == 0) {
            first = iter;
            found_first = true;
            between = !between;
        } else if (strcmp(id, second_id) == 0) {
            second = iter;
            found_second = true;
            between = !between;
        } else if (between) {
            adjacent = false;
        }
    }
    if (!found_first || !found_second || !adjacent) {
        set_error(error, error_size, "Tasks changed; reload and try reordering again.");
        mongoc_cursor_destroy(cursor);
        return false;
    }

    bson_t filter = BSON_INITIALIZER;
    BSON_APPEND_UTF8(&filter, "_id", date);
    bson_append_value(&filter, "tasks", -1, bson_iter_value(&tasks));
    bson_t update = BSON_INITIALIZER;
    bson_t set, reordered;
    BSON_APPEND_DOCUMENT_BEGIN(&update, "$set", &set);
    BSON_APPEND_ARRAY_BEGIN(&set, "tasks", &reordered);
    bson_iter_recurse(&tasks, &iter);
    size_t index = 0;
    while (bson_iter_next(&iter)) {
        char key[24];
        snprintf(key, sizeof(key), "%zu", index++);
        const bson_value_t *value = bson_iter_value(&iter);
        if (strcmp(bson_iter_key(&iter), bson_iter_key(&first)) == 0) {
            value = bson_iter_value(&second);
        } else if (strcmp(bson_iter_key(&iter), bson_iter_key(&second)) == 0) {
            value = bson_iter_value(&first);
        }
        bson_append_value(&reordered, key, -1, value);
    }
    bson_append_array_end(&set, &reordered);
    bson_append_document_end(&update, &set);

    bson_t reply;
    bool ok = mongoc_collection_update_one(store->lists, &filter, &update,
                                           NULL, &reply, &bson_error);
    bson_destroy(&filter);
    bson_destroy(&update);
    mongoc_cursor_destroy(cursor);
    if (!ok) {
        set_bson_error(error, error_size, &bson_error);
        bson_destroy(&reply);
        return false;
    }
    bool matched = reply_has_match(&reply);
    bson_destroy(&reply);
    if (!matched) {
        set_error(error, error_size, "Tasks changed; reload and try reordering again.");
        return false;
    }
    return true;
}

bool
store_import_day(TodoStore *store, const char *date, const TaskList *list,
                 bool *inserted, char *error, size_t error_size)
{
    TaskList copy = {0};
    for (size_t i = 0; i < list->count; i++) {
        if (!task_list_append(&copy, &list->items[i])) {
            task_list_clear(&copy);
            set_error(error, error_size, "Not enough memory to import this daily list.");
            return false;
        }
    }
    bool ok = insert_day(store, date, &copy, inserted, error, error_size);
    task_list_clear(&copy);
    return ok;
}
