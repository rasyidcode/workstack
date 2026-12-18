#define _DEFAULT_SOURCE

#include "ui.h"

#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

typedef enum {
    MODE_NORMAL,
    MODE_INSERT
} EditMode;

typedef struct {
    bool active;
    bool is_new;
    EditMode mode;
    int field;
    size_t cursor;
    Task task;
} TaskForm;

typedef struct {
    TodoStore *store;
    TaskList list;
    char date[TODO_DATE_LEN];
    bool has_list;
    size_t selected;
    TaskForm form;
    bool help;
    bool running;
    char status[512];
} UiState;

static struct termios original_terminal;
static bool terminal_active;
static volatile sig_atomic_t stop_requested;

static void
restore_terminal(void)
{
    if (terminal_active) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &original_terminal);
        terminal_active = false;
        fputs("\033[?25h\033[0m\r\n", stdout);
        fflush(stdout);
    }
}

static void
handle_signal(int signal_number)
{
    (void)signal_number;
    stop_requested = 1;
}

static bool
terminal_start(void)
{
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "The interactive todo UI requires a terminal.\n");
        return false;
    }
    if (tcgetattr(STDIN_FILENO, &original_terminal) != 0) {
        perror("tcgetattr");
        return false;
    }
    struct termios raw = original_terminal;
    cfmakeraw(&raw);
    raw.c_lflag |= ISIG;
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
        perror("tcsetattr");
        return false;
    }
    terminal_active = true;
    atexit(restore_terminal);
    struct sigaction action = {0};
    action.sa_handler = handle_signal;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) != 0
        || sigaction(SIGTERM, &action, NULL) != 0) {
        restore_terminal();
        perror("sigaction");
        return false;
    }
    fputs("\033[?25l", stdout);
    return true;
}

static int
read_key(void)
{
    unsigned char key;
    for (;;) {
        ssize_t count = read(STDIN_FILENO, &key, 1);
        if (count == 1) {
            return key;
        }
        if (count < 0 && errno == EINTR) {
            if (stop_requested) {
                return -1;
            }
            continue;
        }
        return -1;
    }
}

static void
safe_print(const char *text)
{
    for (const unsigned char *cursor = (const unsigned char *)text;
         *cursor != '\0'; cursor++) {
        if (*cursor < 0x20 || *cursor == 0x7f) {
            putchar('?');
        } else {
            putchar(*cursor);
        }
    }
}

static size_t
utf8_next(const char *text, size_t position)
{
    unsigned char lead = (unsigned char)text[position];
    if (lead == '\0') {
        return position;
    }
    size_t width = lead < 0x80 ? 1 : (lead & 0xe0) == 0xc0 ? 2
        : (lead & 0xf0) == 0xe0 ? 3 : (lead & 0xf8) == 0xf0 ? 4 : 1;
    size_t length = strlen(text);
    if (position + width > length) {
        return position + 1;
    }
    return position + width;
}

static size_t
utf8_previous(const char *text, size_t position)
{
    if (position == 0) {
        return 0;
    }
    position--;
    while (position > 0 && ((unsigned char)text[position] & 0xc0) == 0x80) {
        position--;
    }
    return position;
}

static char *
form_field(TaskForm *form, int field, size_t *field_size)
{
    switch (field) {
    case 0:
        *field_size = sizeof(form->task.title);
        return form->task.title;
    case 2:
        *field_size = sizeof(form->task.label);
        return form->task.label;
    case 3:
        *field_size = sizeof(form->task.jira_url);
        return form->task.jira_url;
    default:
        *field_size = 0;
        return NULL;
    }
}

static void
set_status(UiState *state, const char *message)
{
    snprintf(state->status, sizeof(state->status), "%s", message);
}

static bool
reload_day(UiState *state, bool keep_selection)
{
    char selected_id[sizeof(state->list.items[0].id)] = {0};
    if (keep_selection && state->selected < state->list.count) {
        memcpy(selected_id, state->list.items[state->selected].id, sizeof(selected_id));
    }

    char error[512] = {0};
    if (!store_load_day(state->store, state->date, &state->list, &state->has_list,
                        error, sizeof(error))) {
        set_status(state, error);
        return false;
    }

    // Match the on-screen section order without changing order within a section.
    Task *items = state->list.items;
    size_t monitor_count = 0;
    for (size_t i = 0; i < state->list.count; i++) {
        if (strcmp(items[i].section, "Monitor") == 0) {
            if (i != monitor_count) {
                Task task = items[i];
                memmove(&items[monitor_count + 1], &items[monitor_count],
                        (i - monitor_count) * sizeof(*items));
                items[monitor_count] = task;
            }
            monitor_count++;
        }
    }

    if (selected_id[0] != '\0') {
        for (size_t i = 0; i < state->list.count; i++) {
            if (strcmp(items[i].id, selected_id) == 0) {
                state->selected = i;
                return true;
            }
        }
    }
    if (state->selected >= state->list.count && state->list.count > 0) {
        state->selected = state->list.count - 1;
    } else if (state->list.count == 0) {
        state->selected = 0;
    }
    return true;
}

static void
set_current_date(char date[TODO_DATE_LEN])
{
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    strftime(date, TODO_DATE_LEN, "%Y-%m-%d", &local);
}

static bool
shift_date(const char *source, int offset, char destination[TODO_DATE_LEN])
{
    int year = 0;
    int month = 0;
    int day = 0;
    if (sscanf(source, "%4d-%2d-%2d", &year, &month, &day) != 3) {
        return false;
    }
    struct tm value = {
        .tm_year = year - 1900,
        .tm_mon = month - 1,
        .tm_mday = day + offset,
        .tm_isdst = -1
    };
    if (mktime(&value) == (time_t)-1) {
        return false;
    }
    return strftime(destination, TODO_DATE_LEN, "%Y-%m-%d", &value) != 0;
}

static const char *
section_for_display(const char *section)
{
    return strcmp(section, "Monitor") == 0 ? "Monitor" : "Progress";
}

static void
print_task_row(const Task *task, bool selected)
{
    printf("%s[%c] ", selected ? "\033[1;36m> " : "  ",
           task->done ? 'x' : ' ');
    if (task->label[0] != '\0') {
        putchar('[');
        safe_print(task->label);
        fputs("] ", stdout);
    }
    if (task->done) {
        fputs("\033[2m", stdout);
    }
    safe_print(task->title);
    if (task->jira_url[0] != '\0') {
        fputs("  \033[36m", stdout);
        safe_print(task->jira_url);
    }
    printf("\033[0m\r\n");
}

static void
print_field(const char *label, const char *value, bool selected,
            bool insert_mode, size_t cursor)
{
    printf("%s: ", label);
    if (!selected) {
        safe_print(value);
        fputs("\r\n", stdout);
        return;
    }
    size_t length = strlen(value);
    size_t position = 0;
    while (position < length) {
        if (position == cursor) {
            fputs("\033[7m", stdout);
        }
        size_t next = utf8_next(value, position);
        char character[5] = {0};
        size_t length = next - position;
        if (length < sizeof(character)) {
            memcpy(character, value + position, length);
            safe_print(character);
        }
        if (position == cursor) {
            fputs("\033[0m", stdout);
        }
        position = next;
    }
    if (cursor >= length) {
        fputs(insert_mode ? "\033[7m \033[0m" : "\033[7m \033[0m", stdout);
    }
    fputs("\r\n", stdout);
}

static void
draw_form(const TaskForm *form)
{
    fputs("\r\n\033[1mTask editor\033[0m\r\n", stdout);
    print_field("Title", form->task.title, form->field == 0,
                form->mode == MODE_INSERT, form->cursor);
    printf("Section: %s%s\r\n", section_for_display(form->task.section),
           form->field == 1 ? "  < h/l to change >" : "");
    print_field("Label", form->task.label, form->field == 2,
                form->mode == MODE_INSERT, form->cursor);
    print_field("Jira URL", form->task.jira_url, form->field == 3,
                form->mode == MODE_INSERT, form->cursor);
    printf("\r\nMode: %s | j/k fields  h/l move  i insert  a append  x delete\r\n",
           form->mode == MODE_INSERT ? "INSERT" : "NORMAL");
    fputs("Enter: next field  Ctrl-S: save  Esc: normal/cancel\r\n", stdout);
}

static void
draw_help(void)
{
    fputs("\r\n\033[1mVim-style keys\033[0m\r\n"
          "j/k  select task       h/l  previous/next day\r\n"
          "J/K  move task down/up within its section\r\n"
          "g/G  first/last task   Space  complete/uncomplete\r\n"
          "a    add task          i    edit selected task\r\n"
          "n    move selected task to the next day\r\n"
          "m    move task between Monitor and Progress\r\n"
          "x    delete task       ?    close help       q  quit\r\n"
          "In task editor: i/a enter insert mode, Esc returns to normal mode,\r\n"
          "h/l, 0/$, w/b move the cursor, x deletes a character, j/k select fields.\r\n"
          "Ctrl-S saves; use Esc in normal mode to cancel.\r\n", stdout);
}

static void
draw_ui(const UiState *state)
{
    printf("\033[2J\033[H\033[1;35mWorkstack\033[0m  %s  [%s]\r\n",
           state->date, state->form.active
               ? (state->form.mode == MODE_INSERT ? "INSERT" : "NORMAL")
               : "NORMAL");
    fputs("Docker-backed daily work list | h/l days | j/k tasks | ? help | q quit\r\n"
          "-----------------------------------------------------------------------\r\n", stdout);

    const char *sections[] = {"Monitor", "Progress"};
    for (size_t section_index = 0; section_index < 2; section_index++) {
        printf("\r\n\033[1m%s\033[0m\r\n", sections[section_index]);
        bool any = false;
        for (size_t i = 0; i < state->list.count; i++) {
            if (strcmp(state->list.items[i].section, sections[section_index]) != 0) {
                continue;
            }
            any = true;
            print_task_row(&state->list.items[i], i == state->selected);
        }
        if (!any) {
            fputs("  (no tasks)\r\n", stdout);
        }
    }
    if (state->list.count == 0) {
        fputs("\r\n  Add a task with a.\r\n", stdout);
    }
    if (state->form.active) {
        draw_form(&state->form);
    } else if (state->help) {
        draw_help();
    }
    fputs("\r\n\033[2m", stdout);
    safe_print(state->status[0] != '\0'
               ? state->status
               : "a add  i edit  J/K reorder  n next day  Space complete  m section  x delete  q quit");
    fputs("\033[0m\r\n", stdout);
    fflush(stdout);
}

static void
open_form(UiState *state, bool is_new)
{
    memset(&state->form, 0, sizeof(state->form));
    state->form.active = true;
    state->form.is_new = is_new;
    state->form.mode = is_new ? MODE_INSERT : MODE_NORMAL;
    if (is_new) {
        snprintf(state->form.task.section, sizeof(state->form.task.section), "Progress");
        if (state->list.count > 0) {
            snprintf(state->form.task.section, sizeof(state->form.task.section), "%s",
                     state->list.items[state->selected].section);
        }
    } else if (state->list.count > 0) {
        state->form.task = state->list.items[state->selected];
    }
    set_status(state, "Edit fields, then Ctrl-S to save.");
}

static void
cancel_form(UiState *state)
{
    memset(&state->form, 0, sizeof(state->form));
    set_status(state, "Edit cancelled.");
}

static void
save_form(UiState *state)
{
    Task *task = &state->form.task;
    if (task->title[0] == '\0') {
        set_status(state, "Task title cannot be empty.");
        return;
    }
    if (strcmp(task->section, "Monitor") != 0
        && strcmp(task->section, "Progress") != 0) {
        snprintf(task->section, sizeof(task->section), "Progress");
    }
    char error[512] = {0};
    bool ok;
    if (state->form.is_new) {
        ok = store_add_task(state->store, state->date, task, error, sizeof(error));
    } else {
        ok = store_update_task(state->store, state->date, task, error, sizeof(error));
    }
    if (!ok) {
        set_status(state, error);
        return;
    }
    memset(&state->form, 0, sizeof(state->form));
    state->status[0] = '\0';
    reload_day(state, true);
}

static void
form_next_field(UiState *state, int direction)
{
    state->form.field = (state->form.field + direction + 4) % 4;
    size_t size = 0;
    char *value = form_field(&state->form, state->form.field, &size);
    state->form.cursor = value == NULL ? 0 : strlen(value);
}

static void
delete_character(TaskForm *form)
{
    size_t field_size = 0;
    char *value = form_field(form, form->field, &field_size);
    (void)field_size;
    if (value == NULL || value[form->cursor] == '\0') {
        return;
    }
    size_t next = utf8_next(value, form->cursor);
    memmove(value + form->cursor, value + next, strlen(value + next) + 1);
}

static void
backspace_character(TaskForm *form)
{
    size_t field_size = 0;
    char *value = form_field(form, form->field, &field_size);
    (void)field_size;
    if (value == NULL || form->cursor == 0) {
        return;
    }
    size_t previous = utf8_previous(value, form->cursor);
    memmove(value + previous, value + form->cursor, strlen(value + form->cursor) + 1);
    form->cursor = previous;
}

static bool
insert_character(TaskForm *form, unsigned char character)
{
    size_t field_size = 0;
    char *value = form_field(form, form->field, &field_size);
    if (value == NULL || form->field == 1) {
        return false;
    }
    size_t length = strlen(value);
    if (length + 1 >= field_size) {
        return false;
    }
    memmove(value + form->cursor + 1, value + form->cursor,
            length - form->cursor + 1);
    value[form->cursor++] = (char)character;
    return true;
}

static void
move_cursor_word(TaskForm *form, int direction)
{
    size_t field_size = 0;
    char *value = form_field(form, form->field, &field_size);
    (void)field_size;
    if (value == NULL) {
        return;
    }
    size_t length = strlen(value);
    if (direction > 0) {
        while (form->cursor < length && !isspace((unsigned char)value[form->cursor])) {
            form->cursor = utf8_next(value, form->cursor);
        }
        while (form->cursor < length && isspace((unsigned char)value[form->cursor])) {
            form->cursor = utf8_next(value, form->cursor);
        }
    } else {
        if (form->cursor > 0) {
            form->cursor = utf8_previous(value, form->cursor);
        }
        while (form->cursor > 0
               && isspace((unsigned char)value[form->cursor])) {
            form->cursor = utf8_previous(value, form->cursor);
        }
        while (form->cursor > 0) {
            size_t previous = utf8_previous(value, form->cursor);
            if (isspace((unsigned char)value[previous])) {
                break;
            }
            form->cursor = previous;
        }
    }
}

static void
handle_form_key(UiState *state, int key)
{
    TaskForm *form = &state->form;
    if (form->mode == MODE_INSERT) {
        if (key == 27) {
            form->mode = MODE_NORMAL;
            return;
        }
        if (key == 19) {
            save_form(state);
            return;
        }
        if (key == '\r' || key == '\n' || key == '\t') {
            form_next_field(state, 1);
            return;
        }
        if (key == 127 || key == 8) {
            backspace_character(form);
            return;
        }
        if (key >= 0x20 && key != 0x7f) {
            if (!insert_character(form, (unsigned char)key)) {
                set_status(state, "Field limit reached; character was not inserted.");
            } else {
                state->status[0] = '\0';
            }
        }
        return;
    }

    switch (key) {
    case 27:
        cancel_form(state);
        break;
    case 19:
    case 's':
        save_form(state);
        break;
    case '\r':
    case '\n':
    case '\t':
    case 'j':
        form_next_field(state, 1);
        break;
    case 'k':
        form_next_field(state, -1);
        break;
    case 'h':
    case 'l':
        if (form->field == 1) {
            snprintf(form->task.section, sizeof(form->task.section), "%s",
                     strcmp(form->task.section, "Monitor") == 0 ? "Progress" : "Monitor");
        } else {
            size_t field_size = 0;
            char *value = form_field(form, form->field, &field_size);
            (void)field_size;
            if (key == 'h') {
                form->cursor = utf8_previous(value, form->cursor);
            } else {
                form->cursor = utf8_next(value, form->cursor);
            }
        }
        break;
    case '0':
        form->cursor = 0;
        break;
    case '$': {
        size_t field_size = 0;
        char *value = form_field(form, form->field, &field_size);
        (void)field_size;
        if (value != NULL) {
            form->cursor = strlen(value);
        }
        break;
    }
    case 'w':
        move_cursor_word(form, 1);
        break;
    case 'b':
        move_cursor_word(form, -1);
        break;
    case 'i':
        if (form->field != 1) {
            form->mode = MODE_INSERT;
        }
        break;
    case 'a':
        if (form->field != 1) {
            size_t field_size = 0;
            char *value = form_field(form, form->field, &field_size);
            (void)field_size;
            form->cursor = strlen(value);
            form->mode = MODE_INSERT;
        }
        break;
    case 'x':
        delete_character(form);
        break;
    case 'g':
        form->field = 0;
        form->cursor = 0;
        break;
    case 'G':
        form->field = 3;
        form->cursor = strlen(form->task.jira_url);
        break;
    }
}

static bool
shift_day(UiState *state, int offset)
{
    char new_date[TODO_DATE_LEN];
    if (!shift_date(state->date, offset, new_date)) {
        set_status(state, "Could not calculate the selected date.");
        return false;
    }
    if (offset > 0) {
        char error[512] = {0};
        if (!store_ensure_day(state->store, new_date, error, sizeof(error))) {
            set_status(state, error);
            return false;
        }
    }
    snprintf(state->date, sizeof(state->date), "%s", new_date);
    state->selected = 0;
    return reload_day(state, false);
}

static void
reorder_task(UiState *state, int direction)
{
    if (state->list.count == 0) {
        set_status(state, "There is no task to reorder.");
        return;
    }
    size_t selected = state->selected;
    if ((direction < 0 && selected == 0)
        || (direction > 0 && selected + 1 >= state->list.count)) {
        set_status(state, "Task is already at the edge of its section.");
        return;
    }
    size_t neighbor = direction < 0 ? selected - 1 : selected + 1;
    Task *task = &state->list.items[selected];
    Task *other = &state->list.items[neighbor];
    if (strcmp(task->section, other->section) != 0) {
        set_status(state, "Task is already at the edge of its section.");
        return;
    }
    char error[512] = {0};
    if (store_swap_tasks(state->store, state->date, task->id, other->id,
                         task->section, error, sizeof(error))) {
        state->status[0] = '\0';
        reload_day(state, true);
    } else {
        reload_day(state, true);
        set_status(state, error);
    }
}

static void
move_task_to_next_day(UiState *state)
{
    if (state->list.count == 0) {
        set_status(state, "There is no task to move.");
        return;
    }

    char next_date[TODO_DATE_LEN];
    if (!shift_date(state->date, 1, next_date)) {
        set_status(state, "Could not calculate the next date.");
        return;
    }

    Task task = state->list.items[state->selected];
    char error[512] = {0};
    if (!store_move_task(state->store, state->date, next_date, &task,
                         error, sizeof(error))) {
        reload_day(state, true);
        set_status(state, error);
        return;
    }

    snprintf(state->date, sizeof(state->date), "%s", next_date);
    state->status[0] = '\0';
    reload_day(state, true);
}

static void
handle_normal_key(UiState *state, int key)
{
    if (state->help) {
        if (key == '?' || key == 27 || key == 'q') {
            state->help = false;
        }
        return;
    }
    switch (key) {
    case 'q':
        state->running = false;
        break;
    case '?':
        state->help = true;
        break;
    case 'j':
        if (state->selected + 1 < state->list.count) {
            state->selected++;
        }
        break;
    case 'k':
        if (state->selected > 0) {
            state->selected--;
        }
        break;
    case 'J':
        reorder_task(state, 1);
        break;
    case 'K':
        reorder_task(state, -1);
        break;
    case 'n':
        move_task_to_next_day(state);
        break;
    case 'g':
        state->selected = 0;
        break;
    case 'G':
        if (state->list.count > 0) {
            state->selected = state->list.count - 1;
        }
        break;
    case 'h':
    case '[':
        shift_day(state, -1);
        break;
    case 'l':
    case ']':
        shift_day(state, 1);
        break;
    case 'a':
        open_form(state, true);
        break;
    case 'i':
        if (state->list.count > 0) {
            open_form(state, false);
        } else {
            set_status(state, "There is no task to edit; press a to add one.");
        }
        break;
    case ' ':
        if (state->list.count > 0) {
            char error[512] = {0};
            Task *task = &state->list.items[state->selected];
            if (store_toggle_task(state->store, state->date, task,
                                  error, sizeof(error))) {
                task->done = !task->done;
                state->status[0] = '\0';
            } else {
                set_status(state, error);
            }
        }
        break;
    case 'x':
        if (state->list.count > 0) {
            char error[512] = {0};
            Task *task = &state->list.items[state->selected];
            if (store_delete_task(state->store, state->date, task->id,
                                  error, sizeof(error))) {
                state->status[0] = '\0';
                reload_day(state, true);
            } else {
                set_status(state, error);
            }
        }
        break;
    case 'm':
        if (state->list.count > 0) {
            Task task = state->list.items[state->selected];
            snprintf(task.section, sizeof(task.section), "%s",
                     strcmp(task.section, "Monitor") == 0 ? "Progress" : "Monitor");
            char error[512] = {0};
            if (store_update_task(state->store, state->date, &task,
                                  error, sizeof(error))) {
                state->status[0] = '\0';
                reload_day(state, true);
            } else {
                set_status(state, error);
            }
        }
        break;
    }
}

int
todo_ui_run(TodoStore *store)
{
    if (!terminal_start()) {
        return 1;
    }
    UiState state = {
        .store = store,
        .running = true
    };
    set_current_date(state.date);
    char error[512] = {0};
    if (!store_ensure_day(store, state.date, error, sizeof(error))) {
        restore_terminal();
        fprintf(stderr, "Could not create today's list: %s\n", error);
        return 1;
    }
    if (!reload_day(&state, false)) {
        restore_terminal();
        fprintf(stderr, "Could not load today's list: %s\n", state.status);
        task_list_clear(&state.list);
        return 1;
    }

    while (state.running && !stop_requested) {
        draw_ui(&state);
        int key = read_key();
        if (key < 0) {
            break;
        }
        if (state.form.active) {
            handle_form_key(&state, key);
        } else {
            handle_normal_key(&state, key);
        }
    }
    task_list_clear(&state.list);
    restore_terminal();
    return 0;
}
