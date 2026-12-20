#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} Text;

typedef struct {
    char **types;
    size_t count;
} ReturnTypes;

static void
reserve(Text *text,
        size_t extra)
{
    size_t capacity = text->capacity ? text->capacity : 256;
    while (capacity < text->length + extra + 1) capacity *= 2;
    if (capacity != text->capacity) {
        text->data = (char *)realloc(text->data, capacity);
        if (!text->data) {
            fputs("out of memory\n", stderr);
            exit(EXIT_FAILURE);
        }
        text->capacity = capacity;
    }
}

static void
append_n(Text *text,
         const char *value,
         size_t length)
{
    reserve(text, length);
    memcpy(text->data + text->length, value, length);
    text->length += length;
    text->data[text->length] = '\0';
}

static void
append(Text *text,
       const char *value)
{
    append_n(text, value, strlen(value));
}

static char
*range_copy(const char *start,
            size_t length)
{
    char *copy = (char *)malloc(length + 1);
    if (!copy) {
        fputs("out of memory\n", stderr);
        exit(EXIT_FAILURE);
    }
    memcpy(copy, start, length);
    copy[length] = '\0';
    return copy;
}

static int
ident_start(char c)
{
    return isalpha((unsigned char)c) || c == '_';
}

static int
ident_char(char c)
{
    return isalnum((unsigned char)c) || c == '_';
}

static const char
*skip_space(const char *p,
            const char *end)
{
    while (p < end && isspace((unsigned char)*p)) ++p;
    return p;
}

static const char
*skip_trivia(const char *p,
             const char *end)
{
    for (;;) {
        p = skip_space(p, end);
        if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n') ++p;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
            if (p + 1 < end) p += 2;
        } else {
            return p;
        }
    }
}

static const char
*skip_quoted(const char *p,
             const char *end)
{
    char quote = *p++;
    while (p < end) {
        if (*p == '\\' && p + 1 < end) p += 2;
        else if (*p++ == quote) break;
    }
    return p;
}

static int
is_directive_start(const char *p,
                   const char *begin)
{
    const char *line = p;
    while (line > begin && line[-1] != '\n') {
        if (!isspace((unsigned char)line[-1])) return 0;
        --line;
    }
    return 1;
}

static const char
*skip_group(const char *p,
            const char *end,
            char open,
            char close)
{
    size_t depth = 0;
    int quote = 0;
    for (; p < end; ++p) {
        if (quote) {
            if (*p == '\\' && p + 1 < end) ++p;
            else if (*p == quote) quote = 0;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n') ++p;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
            if (p + 1 < end) ++p;
        } else if (*p == '"' || *p == '\'') quote = *p;
        else if (*p == open) ++depth;
        else if (*p == close && --depth == 0) return p + 1;
    }
    return NULL;
}

static int
split_types(const char *begin,
            const char *end,
            ReturnTypes *types)
{
    const char *part = begin, *p;
    size_t paren = 0, bracket = 0;
    int quote = 0;
    for (p = begin; p <= end; ++p) {
        char c = p == end ? ',' : *p;
        if (quote) {
            if (c == '\\' && p + 1 < end) ++p;
            else if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') quote = c;
        else if (p + 1 < end && c == '/' && p[1] == '/') {
            while (p < end && *p != '\n') ++p;
        } else if (p + 1 < end && c == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
            if (p + 1 < end) ++p;
        }
        else if (c == '(') ++paren;
        else if (c == ')' && paren) --paren;
        else if (c == '[') ++bracket;
        else if (c == ']' && bracket) --bracket;
        else if (c == ',' && paren == 0 && bracket == 0) {
            const char *first = skip_space(part, p);
            const char *last = p;
            while (last > first && isspace((unsigned char)last[-1])) --last;
            if (first == last) return 0;
            types->types = (char **)realloc(types->types,
                                            (types->count + 1) * sizeof(char *));
            if (!types->types) return 0;
            types->types[types->count++] = range_copy(first, (size_t)(last - first));
            part = p + 1;
        }
    }
    return types->count >= 2;
}

/* Adds a generated member identifier at the abstract declarator's name slot. */
static char
*make_member(const char *type,
             size_t index)
{
    char field[64], *result;
    const char *p, *end = type + strlen(type), *declarator = end;
    Text out = {0};
    int quote = 0;
    size_t i;
    snprintf(field, sizeof(field), "dsconv_value_%lu", (unsigned long)index);

    for (p = type; p < end; ++p) {
        if (quote) {
            if (*p == '\\' && p + 1 < end) ++p;
            else if (*p == quote) quote = 0;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n') ++p;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
            if (p + 1 < end) ++p;
        } else if (*p == '"' || *p == '\'') quote = *p;
        else if (*p == '*' || *p == '(' || *p == '[') {
            declarator = p;
            break;
        }
    }
    append_n(&out, type, (size_t)(declarator - type));
    if (declarator == end) {
        append(&out, " ");
        append(&out, field);
    } else if (*declarator == '[') {
        append(&out, field);
        append_n(&out, declarator, (size_t)(end - declarator));
    } else if (*declarator == '*') {
        const char *slot = declarator, *q = declarator;
        for (;;) {
            while (q < end && isspace((unsigned char)*q)) ++q;
            if (q < end && *q == '*') {
                slot = ++q;
                continue;
            }
            if (q < end && ident_start(*q)) {
                const char *word_end = q + 1;
                size_t word_length;
                while (word_end < end && ident_char(*word_end)) ++word_end;
                word_length = (size_t)(word_end - q);
                if ((word_length == 5 && strncmp(q, "const", 5) == 0) ||
                    (word_length == 8 && strncmp(q, "volatile", 8) == 0) ||
                    (word_length == 8 && strncmp(q, "restrict", 8) == 0)) {
                    q = word_end;
                    slot = q;
                    continue;
                }
            }
            break;
        }
        if (slot < end && !isspace((unsigned char)slot[-1])) append(&out, " ");
        append_n(&out, declarator, (size_t)(slot - declarator));
        append(&out, field);
        append_n(&out, slot, (size_t)(end - slot));
    } else {
        const char *close = skip_group(declarator, end, '(', ')');
        if (!close) {
            free(out.data);
            return NULL;
        }
        p = declarator + 1;
        while (p < close - 1 && isspace((unsigned char)*p)) ++p;
        if (p == close - 1 || *p != '*') {
            free(out.data);
            return NULL;
        }
        append_n(&out, declarator, (size_t)(close - declarator - 1));
        if (close - 2 >= declarator && ident_char(close[-2])) append(&out, " ");
        append(&out, field);
        append_n(&out, close - 1, (size_t)(end - (close - 1)));
    }
    append(&out, ";");
    result = out.data;
    for (i = 0; i < out.length; ++i) {
        if (result[i] == '\n') result[i] = ' ';
    }
    return result;
}

static const char
*find_function(const char *start,
               const char *end,
               char *name,
               size_t name_size,
               const char **params)
{
    const char *p = start, *last_name = NULL;
    while (p < end) {
        p = skip_trivia(p, end);
        if (p >= end) break;
        if (*p == '#' && is_directive_start(p, start)) return NULL;
        if (ident_start(*p)) {
            const char *word = p++;
            while (p < end && ident_char(*p)) ++p;
            if ((size_t)(p - word) == 13 && strncmp(word, "__attribute__", 13) == 0) {
                p = skip_trivia(p, end);
                if (p < end && *p == '(') {
                    p = skip_group(p, end, '(', ')');
                    if (!p) return NULL;
                }
            } else if ((size_t)(p - word) == 10 && strncmp(word, "__declspec", 10) == 0) {
                p = skip_trivia(p, end);
                if (p < end && *p == '(') {
                    p = skip_group(p, end, '(', ')');
                    if (!p) return NULL;
                }
            } else {
                last_name = word;
            }
        } else if (*p == '(') {
            if (!last_name) return NULL;
            {
                const char *q = last_name;
                while (q < end && ident_char(*q)) ++q;
                if ((size_t)(q - last_name) >= name_size) return NULL;
                memcpy(name, last_name, (size_t)(q - last_name));
                name[q - last_name] = '\0';
            }
            *params = p;
            return p;
        } else if (*p == ';' || *p == '{') {
            return NULL;
        } else {
            ++p;
        }
    }
    return NULL;
}

static const char
*find_declaration_end(const char *p,
                      const char *end)
{
    size_t paren = 0, bracket = 0;
    while (p < end) {
        if (*p == '"' || *p == '\'') {
            p = skip_quoted(p, end);
        } else if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n') ++p;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
            if (p + 1 < end) p += 2;
        } else if (*p == '(') {
            ++paren;
            ++p;
        } else if (*p == ')' && paren) {
            --paren;
            ++p;
        } else if (*p == '[') {
            ++bracket;
            ++p;
        } else if (*p == ']' && bracket) {
            --bracket;
            ++p;
        } else if (paren == 0 && bracket == 0 &&
                   (*p == '{' || *p == ';')) {
            return p;
        } else {
            ++p;
        }
    }
    return end;
}

static const char
*find_storage_prefix(const char *start,
                     const char *end)
{
    const char *cursor = end;
    for (;;) {
        const char *word_end, *word;
        size_t length;
        while (cursor > start && isspace((unsigned char)cursor[-1])) --cursor;
        word_end = cursor;
        while (cursor > start && ident_char(cursor[-1])) --cursor;
        word = cursor;
        length = (size_t)(word_end - word);
        if ((length == 6 && strncmp(word, "static", 6) == 0) ||
            (length == 6 && strncmp(word, "extern", 6) == 0) ||
            (length == 6 && strncmp(word, "inline", 6) == 0) ||
            (length == 8 && strncmp(word, "_Noreturn", 8) == 0) ||
            (length == 8 && strncmp(word, "__inline", 8) == 0) ||
            (length == 10 && strncmp(word, "__inline__", 10) == 0)) {
            end = word;
        } else {
            return end;
        }
    }
}

static int
is_signature_line(const char *p,
                  const char *source_start)
{
    const char *line = p, *cursor;
    while (line > source_start && line[-1] != '\n') --line;
    cursor = skip_space(line, p);
    if (cursor == p) return 1;
    while (cursor < p) {
        const char *word = cursor;
        size_t length;
        while (cursor < p && ident_char(*cursor)) ++cursor;
        length = (size_t)(cursor - word);
        if (!((length == 6 && strncmp(word, "static", 6) == 0) ||
              (length == 6 && strncmp(word, "extern", 6) == 0) ||
              (length == 6 && strncmp(word, "inline", 6) == 0) ||
              (length == 8 && strncmp(word, "_Noreturn", 8) == 0) ||
              (length == 8 && strncmp(word, "__inline", 8) == 0) ||
              (length == 10 && strncmp(word, "__inline__", 10) == 0))) {
            return 0;
        }
        cursor = skip_space(cursor, p);
    }
    return 1;
}

static int
read_source(const char *path,
            Text *source)
{
    FILE *file = fopen(path, "rb");
    long length;
    if (!file) return 0;
    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return 0;
    }
    reserve(source, (size_t)length);
    source->length = fread(source->data, 1, (size_t)length, file);
    source->data[source->length] = '\0';
    fclose(file);
    return source->length == (size_t)length;
}

static void
append_quoted_argument(Text *command,
                       const char *argument)
{
    size_t slashes = 0;
    append(command, " \"");
    while (*argument) {
        if (*argument == '\\') {
            ++slashes;
        } else {
            size_t count = *argument == '"' ? slashes * 2 + 1 : slashes;
            while (count--) append(command, "\\");
            append_n(command, argument, 1);
            slashes = 0;
        }
        ++argument;
    }
    while (slashes--) append(command, "\\\\");
    append(command, "\"");
}

static int
run_gcc_preprocessor(const char *input,
                     char **options,
                     size_t option_count,
                     Text *source)
{
    char gcc_path[MAX_PATH], temp_path[MAX_PATH], temp_dir[MAX_PATH];
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    Text command = {0};
    DWORD length, exit_code;
    size_t i;
    int success = 0;

    length = SearchPathA(NULL, "gcc.exe", NULL, MAX_PATH, gcc_path, NULL);
    if (length == 0 || length >= MAX_PATH) {
        fprintf(stderr, "Cannot find gcc.exe required for macro expansion.\n");
        return 0;
    }
    length = GetTempPathA(MAX_PATH, temp_dir);
    if (length == 0 || length >= MAX_PATH ||
        GetTempFileNameA(temp_dir, "dsm", 0, temp_path) == 0) {
        fprintf(stderr, "Cannot create a temporary file for GCC preprocessing.\n");
        return 0;
    }
    append_quoted_argument(&command, gcc_path);
    append(&command, " -E -P");
    for (i = 0; i < option_count; ++i) {
        append_quoted_argument(&command, options[i]);
    }
    append_quoted_argument(&command, input);
    append(&command, " -o");
    append_quoted_argument(&command, temp_path);
    if (command.length && command.data[0] == ' ') {
        memmove(command.data, command.data + 1, command.length--);
        command.data[command.length] = '\0';
    }

    memset(&startup, 0, sizeof(startup));
    memset(&process, 0, sizeof(process));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessA(gcc_path, command.data, NULL, NULL, TRUE,
                        CREATE_NO_WINDOW, NULL, NULL, &startup, &process)) {
        fprintf(stderr, "Unable to start GCC preprocessing (Windows error %lu).\n",
                (unsigned long)GetLastError());
        goto cleanup;
    }
    CloseHandle(process.hThread);
    if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(process.hProcess, &exit_code)) {
        fprintf(stderr, "Unable to wait for GCC preprocessing.\n");
        CloseHandle(process.hProcess);
        goto cleanup;
    }
    CloseHandle(process.hProcess);
    if (exit_code != 0) {
        fprintf(stderr, "GCC preprocessing failed for %s.\n", input);
        goto cleanup;
    }
    if (!read_source(temp_path, source)) {
        fprintf(stderr, "Unable to read GCC preprocessor output for %s.\n", input);
        goto cleanup;
    }
    success = 1;

cleanup:
    DeleteFileA(temp_path);
    free(command.data);
    return success;
}

static int
add_argument(char ***arguments,
             size_t *count,
             const char *value)
{
    char **grown = (char **)realloc(*arguments, (*count + 1) * sizeof(char *));
    if (!grown) return 0;
    *arguments = grown;
    (*arguments)[*count] = range_copy(value, strlen(value));
    ++*count;
    return 1;
}

static int
is_separate_cpp_option(const char *argument)
{
    static const char *options[] = {
        "-I", "-D", "-U", "-include", "-imacros", "-isystem", "-iquote"
    };
    size_t i;
    for (i = 0; i < sizeof(options) / sizeof(options[0]); ++i) {
        if (strcmp(argument, options[i]) == 0) return 1;
    }
    return 0;
}

static int
write_processed(const char *input,
                const Text *output)
{
    char path[MAX_PATH];
    char component[MAX_PATH];
    const char *p = input;
    FILE *file;
    size_t used = 0;
    int absolute = ident_start(input[0]) && input[1] == ':' &&
                   (input[2] == '\\' || input[2] == '/');

    used = (size_t)snprintf(path, sizeof(path), "processed");
    if (used >= sizeof(path)) return 0;
    if (absolute) {
        int written = snprintf(path + used, sizeof(path) - used,
                               "\\_absolute\\%c", input[0]);
        if (written < 0 || (size_t)written >= sizeof(path) - used) return 0;
        used += (size_t)written;
        p = input + 3;
    } else {
        while (p[0] == '.' && (p[1] == '\\' || p[1] == '/')) p += 2;
    }
    while (*p) {
        const char *start;
        size_t length;
        int written;
        while (*p == '\\' || *p == '/') ++p;
        if (!*p) break;
        start = p;
        while (*p && *p != '\\' && *p != '/') ++p;
        length = (size_t)(p - start);
        if (length == 1 && start[0] == '.') continue;
        if (length == 2 && start[0] == '.' && start[1] == '.') {
            strcpy(component, "_parent_");
        } else {
            if (length >= sizeof(component)) {
                fprintf(stderr, "Path component is too long in %s\n", input);
                return 0;
            }
            memcpy(component, start, length);
            component[length] = '\0';
        }
        written = snprintf(path + used, sizeof(path) - used, "\\%s", component);
        if (written < 0 || (size_t)written >= sizeof(path) - used) {
            fprintf(stderr, "Output path is too long for %s\n", input);
            return 0;
        }
        used += (size_t)written;
    }
    if (used == strlen("processed")) {
        fprintf(stderr, "Input path has no filename: %s\n", input);
        return 0;
    }
    if (!CreateDirectoryA("processed", NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        fprintf(stderr, "Cannot create processed directory (error %lu).\n",
                (unsigned long)GetLastError());
        return 0;
    }
    {
        char *slash = strchr(path + strlen("processed") + 1, '\\');
        while (slash) {
            char saved = *slash;
            *slash = '\0';
            if (!CreateDirectoryA(path, NULL) &&
                GetLastError() != ERROR_ALREADY_EXISTS) {
                fprintf(stderr, "Cannot create output directory %s (error %lu).\n",
                        path, (unsigned long)GetLastError());
                *slash = saved;
                return 0;
            }
            *slash = saved;
            slash = strchr(slash + 1, '\\');
        }
    }
    file = fopen(path, "wb");
    if (!file) {
        fprintf(stderr, "Cannot write %s\n", path);
        return 0;
    }
    if (fwrite(output->data, 1, output->length, file) != output->length) {
        fclose(file);
        return 0;
    }
    fclose(file);
    printf("%s\n", path);
    return 1;
}

static int
transform(const Text *source,
          Text *output)
{
    const char *s = source->data, *end = s + source->length, *p = s;
    size_t brace_depth = 0, paren_depth = 0, bracket_depth = 0;
    size_t generated_count = 0, known_count = 0;
    char **known_tags = NULL, **known_signatures = NULL;
    while (p < end) {
        const char *group_end, *decl_end, *params, *param_end;
        const char *prefix_start;
        char function[256], tag[320];
        Text signature = {0};
        ReturnTypes types = {0};
        int candidate = 0, emit_struct = 1;

        if (*p == '"' || *p == '\'') {
            p = skip_quoted(p, end);
            continue;
        }
        if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n') ++p;
            continue;
        }
        if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
            if (p + 1 < end) p += 2;
            continue;
        }
        if (*p == '#' && is_directive_start(p, s)) {
            while (p < end && *p != '\n') {
                if (*p == '\\' && p + 1 < end) ++p;
                ++p;
            }
            continue;
        }
        if (*p == '{') ++brace_depth;
        else if (*p == '}' && brace_depth) --brace_depth;
        if (*p == '(' && brace_depth == 0 &&
            paren_depth == 0 && bracket_depth == 0 &&
            is_signature_line(p, s)) candidate = 1;
        if (!candidate) {
            if (*p == '(') ++paren_depth;
            else if (*p == ')' && paren_depth) --paren_depth;
            else if (*p == '[') ++bracket_depth;
            else if (*p == ']' && bracket_depth) --bracket_depth;
            ++p;
            continue;
        }
        group_end = skip_group(p, end, '(', ')');
        if (!group_end || !split_types(p + 1, group_end - 1, &types)) {
            ++paren_depth;
            ++p;
            continue;
        }
        if (!find_function(group_end, end, function, sizeof(function), &params)) {
            ++paren_depth;
            ++p;
            goto free_types;
        }
        if (snprintf(tag, sizeof(tag), "dsconv_generated_return_%s", function) >=
            (int)sizeof(tag)) {
            fprintf(stderr, "Function name is too long near byte %lu.\n",
                    (unsigned long)(p - s));
            return 0;
        }
        {
            size_t i;
            for (i = 0; i < types.count; ++i) {
                if (i) append(&signature, ",");
                append(&signature, types.types[i]);
            }
            for (i = 0; i < known_count; ++i) {
                if (strcmp(known_tags[i], tag) == 0) {
                    if (strcmp(known_signatures[i], signature.data) != 0) {
                        fprintf(stderr, "Conflicting multi-return declarations for %s.\n",
                                function);
                        free(signature.data);
                        return 0;
                    }
                    emit_struct = 0;
                    break;
                }
            }
            if (emit_struct) {
                known_tags = (char **)realloc(known_tags,
                                              (known_count + 1) * sizeof(char *));
                known_signatures = (char **)realloc(
                    known_signatures, (known_count + 1) * sizeof(char *));
                if (!known_tags || !known_signatures) {
                    fputs("out of memory\n", stderr);
                    exit(EXIT_FAILURE);
                }
                known_tags[known_count] = range_copy(tag, strlen(tag));
                known_signatures[known_count] = signature.data;
                ++known_count;
                signature.data = NULL;
            }
            free(signature.data);
        }
        param_end = skip_group(params, end, '(', ')');
        if (!param_end) {
            fprintf(stderr, "Unclosed parameter list for %s.\n", function);
            return 0;
        }
        decl_end = find_declaration_end(param_end, end);
        prefix_start = find_storage_prefix(s, p);
        append_n(output, s, (size_t)(prefix_start - s));
        if (emit_struct) {
            if (generated_count++ == 0) {
                append(output, "/* generated multi-return structs */\n");
            }
            append(output, "struct ");
            append(output, tag);
            append(output, " {\n");
            {
                size_t i;
                for (i = 0; i < types.count; ++i) {
                    char *member = make_member(types.types[i], i);
                    if (!member) {
                        fprintf(stderr, "Unsupported or invalid return type '%s' in %s.\n",
                                types.types[i], function);
                        return 0;
                    }
                    append(output, "    ");
                    append(output, member);
                    append(output, "\n");
                    free(member);
                }
            }
            append(output, "};\n");
        }
        append_n(output, prefix_start, (size_t)(p - prefix_start));
        append(output, "struct ");
        append(output, tag);
        append_n(output, group_end, (size_t)(decl_end - group_end));
        if (decl_end < end && *decl_end == '{') {
            char marker[400];
            snprintf(marker, sizeof(marker),
                     " /*DSCONV_MULTI_RETURN:%s:%lu*/ ", tag,
                     (unsigned long)types.count);
            append(output, marker);
        }
        s = decl_end;
        p = decl_end;
free_types:
        {
            size_t i;
            for (i = 0; i < types.count; ++i) free(types.types[i]);
            free(types.types);
        }
    }
    if (s < end) append_n(output, s, (size_t)(end - s));
    while (known_count) {
        --known_count;
        free(known_tags[known_count]);
        free(known_signatures[known_count]);
    }
    free(known_tags);
    free(known_signatures);
    return 1;
}

int
main(int argc,
     char **argv)
{
    char **options = NULL, **inputs = NULL;
    size_t option_count = 0, input_count = 0, i;
    int ok = 1, read_options = 1;
    if (argc < 2) {
        fprintf(stderr, "Usage: backend.exe [-Ipath] [-Dname=value] source.c [...]\n");
        return EXIT_FAILURE;
    }
    for (i = 1; i < (size_t)argc; ++i) {
        const char *argument = argv[i];
        if (read_options && strcmp(argument, "--") == 0) {
            read_options = 0;
        } else if (read_options && argument[0] == '-') {
            if (strcmp(argument, "-o") == 0) {
                fprintf(stderr, "backend.exe controls its own output paths; -o is not supported.\n");
                ok = 0;
                break;
            }
            if (!add_argument(&options, &option_count, argument)) {
                ok = 0;
                break;
            }
            if (is_separate_cpp_option(argument)) {
                if (i + 1 >= (size_t)argc) {
                    fprintf(stderr, "Missing value for GCC option %s.\n", argument);
                    ok = 0;
                    break;
                }
                if (!add_argument(&options, &option_count, argv[++i])) {
                    ok = 0;
                    break;
                }
            }
        } else if (!add_argument(&inputs, &input_count, argument)) {
            ok = 0;
            break;
        }
    }
    if (input_count == 0) {
        fprintf(stderr, "No input source files were provided.\n");
        ok = 0;
    }
    for (i = 0; ok && i < input_count; ++i) {
        Text source = {0}, output = {0};
        if (!run_gcc_preprocessor(inputs[i], options, option_count, &source)) {
            ok = 0;
        } else if (!transform(&source, &output) ||
                   !write_processed(inputs[i], &output)) {
            ok = 0;
        }
        free(source.data);
        free(output.data);
    }
    for (i = 0; i < option_count; ++i) free(options[i]);
    for (i = 0; i < input_count; ++i) free(inputs[i]);
    free(options);
    free(inputs);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
