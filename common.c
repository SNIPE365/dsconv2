#include "dsconv2_internal.h"

void
*xrealloc(void *ptr,
          size_t size)
{
    ptr = realloc(ptr, size != 0 ? size : 1);
    if (ptr == NULL) {
        fputs("Out of memory.\n", stderr);
        exit(EXIT_FAILURE);
    }
    return ptr;
}

(int,
 Buffer)
read_file(const char *path)
{
    Buffer buffer = {NULL, 0};

    FILE *file = fopen(path, "rb");

    long length;

    if (file == NULL) {
        fprintf(stderr, "Unable to open file: %s\n", path);
        return 0, (Buffer){NULL, 0};
    }
    if (fseek(file, 0, SEEK_END) == 0 && (length = ftell(file)) >= 0 &&
        fseek(file, 0, SEEK_SET) == 0) {
        buffer.data = (char *)malloc((size_t)length + 1);
        if (buffer.data == NULL) {
            fprintf(stderr, "Unable to allocate memory for: %s\n", path);
            fclose(file);
            return 0, (Buffer){NULL, 0};
        }
        buffer.length = fread(buffer.data, 1, (size_t)length, file);
        if (buffer.length == (size_t)length && !ferror(file)) {
            buffer.data[length] = '\0';
            fclose(file);
            return 1, buffer;
        }
        free(buffer.data);
    }
    fprintf(stderr, "Unable to read file: %s\n", path);
    fclose(file);
    return 0, (Buffer){NULL, 0};
}

char
*copy_string_range(const char *start,
                   size_t length)
{
    char *copy = (char *)xrealloc(NULL, length + 1);
    memcpy(copy, start, length);
    copy[length] = '\0';
    return copy;
}

int
string_list_find(const StringList *list,
                 const char *value,
                 size_t length,
                 int ignore_case)
{
    size_t index;
    for (index = 0; index < list->count; ++index) {
        if (strlen(list->items[index]) == length &&
            (ignore_case ? _strnicmp(list->items[index], value, length)
                         : strncmp(list->items[index], value, length)) == 0) {
            return 1;
        }
    }
    return 0;
}

int
string_list_contains(const StringList *list,
                     const char *value)
{
    return string_list_find(list, value, strlen(value), 1);
}

void
string_list_add(StringList *list,
                const char *value)
{
    *LIST_PUSH(list) = copy_string_range(value, strlen(value));
}

void
string_list_add_unique(StringList *list,
                       const char *value,
                       size_t length)
{
    if (!string_list_find(list, value, length, 0)) {
        *LIST_PUSH(list) = copy_string_range(value, length);
    }
}

void
string_list_free(StringList *list)
{
    while (list->count > 0) {
        free(list->items[--list->count]);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

char
*resolve_path(const char *path)
{
    char resolved[MAX_PATH];
    DWORD length = GetFullPathNameA(path, MAX_PATH, resolved, NULL);

    return length > 0 && length < MAX_PATH
               ? copy_string_range(resolved, length)
               : NULL;
}

int
is_identifier_start(char character)
{
    return isalpha((unsigned char)character) || character == '_';
}

int
is_identifier_part(char character)
{
    return isalnum((unsigned char)character) || character == '_';
}

int
word_is(const char *word,
        size_t length,
        const char *expected)
{
    return strlen(expected) == length && strncmp(word, expected, length) == 0;
}

const char
*find_line_end(const char *line,
               const char *end)
{
    const char *newline = (const char *)memchr(line, '\n', (size_t)(end - line));
    return newline != NULL ? newline : end;
}
