#include "dsconv2_internal.h"

void *xrealloc(void *ptr, size_t size)
{
    ptr = realloc(ptr, size != 0 ? size : 1);
    if (ptr == NULL) {
        fputs("Out of memory.\n", stderr);
        exit(EXIT_FAILURE);
    }
    return ptr;
}

int read_file(const char *path, Buffer *buffer)
{
    FILE *file = fopen(path, "rb");
    long length;

    if (file == NULL) {
        fprintf(stderr, "Unable to open file: %s\n", path);
        return 0;
    }
    if (fseek(file, 0, SEEK_END) == 0 && (length = ftell(file)) >= 0 &&
        fseek(file, 0, SEEK_SET) == 0) {
        buffer->data = (char *)malloc((size_t)length + 1);
        if (buffer->data == NULL) {
            fprintf(stderr, "Unable to allocate memory for: %s\n", path);
            fclose(file);
            return 0;
        }
        buffer->length = fread(buffer->data, 1, (size_t)length, file);
        if (buffer->length == (size_t)length && !ferror(file)) {
            buffer->data[length] = '\0';
            fclose(file);
            return 1;
        }
        free(buffer->data);
        buffer->data = NULL;
    }
    fprintf(stderr, "Unable to read file: %s\n", path);
    fclose(file);
    return 0;
}

char *copy_string_range(const char *start, size_t length)
{
    char *copy = (char *)xrealloc(NULL, length + 1);
    memcpy(copy, start, length);
    copy[length] = '\0';
    return copy;
}

int string_list_find(const StringList *list, const char *value, size_t length,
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

int string_list_contains(const StringList *list, const char *value)
{
    return string_list_find(list, value, strlen(value), 1);
}

void string_list_add(StringList *list, const char *value)
{
    *LIST_PUSH(list) = copy_string_range(value, strlen(value));
}

void string_list_add_unique(StringList *list, const char *value, size_t length)
{
    if (!string_list_find(list, value, length, 0)) {
        *LIST_PUSH(list) = copy_string_range(value, length);
    }
}

void string_list_free(StringList *list)
{
    while (list->count > 0) {
        free(list->items[--list->count]);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

int resolve_path(const char *path, char resolved[MAX_PATH])
{
    DWORD length = GetFullPathNameA(path, MAX_PATH, resolved, NULL);
    return length > 0 && length < MAX_PATH;
}

int is_identifier_start(char character)
{
    return isalpha((unsigned char)character) || character == '_';
}

int is_identifier_part(char character)
{
    return isalnum((unsigned char)character) || character == '_';
}

int word_is(const char *word, size_t length, const char *expected)
{
    return strlen(expected) == length && strncmp(word, expected, length) == 0;
}

const char *find_line_end(const char *line, const char *end)
{
    const char *newline = (const char *)memchr(line, '\n', (size_t)(end - line));
    return newline != NULL ? newline : end;
}

/* Collects every macro named by #ifdef/#ifndef/#if/#elif in the source. */
static void collect_conditional_macros(const Buffer *source, StringList *macros)
{
    const char *end = source->data + source->length, *line, *line_end;

    for (line = source->data; line < end; line = line_end + (line_end < end)) {
        const char *cursor = line, *word;
        size_t length;

        line_end = find_line_end(line, end);
        while (cursor < line_end && isspace((unsigned char)*cursor)) {
            ++cursor;
        }
        if (cursor == line_end || *cursor != '#') {
            continue;
        }
        for (++cursor; cursor < line_end && isspace((unsigned char)*cursor);) {
            ++cursor;
        }
        for (word = cursor; cursor < line_end && isalpha((unsigned char)*cursor);) {
            ++cursor;
        }
        length = (size_t)(cursor - word);
        if (word_is(word, length, "ifdef") || word_is(word, length, "ifndef")) {
            while (cursor < line_end && isspace((unsigned char)*cursor)) {
                ++cursor;
            }
            if (cursor < line_end && is_identifier_start(*cursor)) {
                for (word = cursor++; cursor < line_end && is_identifier_part(*cursor);) {
                    ++cursor;
                }
                string_list_add_unique(macros, word, (size_t)(cursor - word));
            }
        } else if (word_is(word, length, "if") || word_is(word, length, "elif")) {
            while (cursor < line_end) {
                if (isdigit((unsigned char)*cursor)) {
                    while (cursor < line_end && is_identifier_part(*cursor)) {
                        ++cursor;
                    }
                } else if (!is_identifier_start(*cursor)) {
                    ++cursor;
                } else {
                    for (word = cursor++; cursor < line_end && is_identifier_part(*cursor);) {
                        ++cursor;
                    }
                    length = (size_t)(cursor - word);
                    if (!word_is(word, length, "defined") &&
                        !(length >= 2 && word[0] == '_' && word[1] == '_')) {
                        string_list_add_unique(macros, word, length);
                    }
                }
            }
        }
    }
}

static int is_defined(const StringList *defines, const char *macro)
{
    size_t index;
    for (index = 0; index < defines->count; ++index) {
        if (word_is(defines->items[index], strcspn(defines->items[index], "="), macro)) {
            return 1;
        }
    }
    return 0;
}

static void print_no_input_error(void)
{
    HANDLE error_handle = GetStdHandle(STD_ERROR_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO console_info;
    WORD red_attributes;
    int can_color = GetConsoleScreenBufferInfo(error_handle, &console_info);

    fputs("DSCONV: ", stderr);
    if (can_color) {
        red_attributes =
            (console_info.wAttributes &
             ~(FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE |
               FOREGROUND_INTENSITY)) |
            FOREGROUND_RED | FOREGROUND_INTENSITY;
        can_color = SetConsoleTextAttribute(error_handle, red_attributes);
    }
    fputs("fatal error", stderr);
    if (can_color) {
        SetConsoleTextAttribute(error_handle, console_info.wAttributes);
    }
    fputs(": no input file(s) specified\nProcessing Terminated.\n", stderr);
}

static void print_usage(const char *program)
{
    fprintf(stderr,
            "Usage: %s [options] main.c [other.c ...]\n"
            "Options:\n"
            "  -all-sources              Scan all structures in each source file\n"
            "  -scan-includes on|off     Scan included files (default off)\n"
            "  -include-dir PATH         Add a Clang header search directory\n"
            "  -define NAME[=VALUE]      Define a preprocessor macro for Clang\n"
            "  -scan-header PATH         Scan this included header\n"
            "  -skip-header PATH         Exclude this included header\n"
            "  -skip-source PATH         Exclude this source file\n"
            "  -scan-comments on|off     Scan comments (default on)\n"
            "  -scan-conditionals on|off Scan #if branches (default on)\n"
            "  -scan-nested on|off       Include nested structures (default on)\n"
            "  -include-tag TAG...       Include #N, [#N..M], or (TAG TAG ...)\n"
            "  -exclude-tag TAG...       Exclude #N, [#N..M], or (TAG TAG ...)\n"
            "Prefix any selector with filename.c:, e.g. filename.c:#N,\n"
            "filename.c:[#N..#M], or filename.c:(#N #M #O).\n"
            "By default, secondary .c files contribute only referenced types;\n"
            "comments, conditional branches, and nested structures are scanned;\n"
            "comment results are printed wrapped in /* ... */. Includes default\n"
            "to off and can be selected individually with -scan-header.\n"
            "Recognized kinds: struct, union, enum, array, pointer-array.\n"
            "Standalone scalar pointers are ignored. Tags include absolute path,\n"
            "location, kind, name, and parent/member path.\n",
            program);
}

static int parse_options(int argc, char **argv, Options *options)
{
    enum { FLAG, TOGGLE, LIST, PATH, TAG_LIST };
    static const struct {
        const char *name;
        size_t offset;
        int kind;
    } table[] = {
        {"-all-sources", offsetof(Options, all_sources), FLAG},
        {"-scan-comments", offsetof(Options, scan_comments), TOGGLE},
        {"-scan-conditionals", offsetof(Options, scan_conditionals), TOGGLE},
        {"-scan-nested", offsetof(Options, scan_nested), TOGGLE},
        {"-scan-includes", offsetof(Options, all_includes), TOGGLE},
        {"-all-includes", offsetof(Options, all_includes), TOGGLE},
        {"-scan-header", offsetof(Options, scan_headers), PATH},
        {"-include-dir", offsetof(Options, include_dirs), PATH},
        {"-define", offsetof(Options, defines), LIST},
        {"-skip-header", offsetof(Options, skip_headers), PATH},
        {"-skip-source", offsetof(Options, skip_sources), PATH},
        {"-include-tag", offsetof(Options, include_tags), TAG_LIST},
        {"-exclude-tag", offsetof(Options, exclude_tags), TAG_LIST},
    };
    const size_t entries = sizeof(table) / sizeof(table[0]);
    int index, positional_only = 0;

    options->scan_comments = options->scan_conditionals = options->scan_nested = 1;

    for (index = 1; index < argc; ++index) {
        const char *argument = argv[index], *value = argument;
        char resolved[MAX_PATH], *target;
        size_t entry;

        if (strcmp(argument, "-?") == 0 || strcmp(argument, "/?") == 0 ||
            strcmp(argument, "-help") == 0) {
            print_usage(argv[0]);
            return 2;
        }
        if (positional_only || argument[0] != '-') {
            const char *extension = strrchr(argument, '.');
            if (extension == NULL || _stricmp(extension, ".c") != 0) {
                fprintf(stderr, "Input must be a .c file: %s\n", argument);
                return 0;
            }
            if (!resolve_path(argument, resolved)) {
                fprintf(stderr, "Unable to resolve input file path: %s\n", argument);
                return 0;
            }
            string_list_add(&options->sources, resolved);
            continue;
        }
        if (strcmp(argument, "--") == 0) {
            positional_only = 1;
            continue;
        }
        for (entry = 0; entry < entries && strcmp(argument, table[entry].name) != 0;) {
            ++entry;
        }
        if (entry == entries) {
            fprintf(stderr, "Unknown option: %s\n", argument);
            return 0;
        }
        target = (char *)options + table[entry].offset;
        if (table[entry].kind <= TOGGLE) {
            *(int *)target = 1;
            if (table[entry].kind == TOGGLE && index + 1 < argc &&
                (_stricmp(argv[index + 1], "on") == 0 ||
                 _stricmp(argv[index + 1], "off") == 0)) {
                *(int *)target = _stricmp(argv[++index], "on") == 0;
            }
            continue;
        }
        if (index + 1 >= argc) {
            fprintf(stderr, "Option requires a value: %s\n", argument);
            return 0;
        }
        value = argv[++index];
        if (table[entry].kind == PATH) {
            if (!resolve_path(value, resolved)) {
                fprintf(stderr, "Unable to resolve path: %s\n", value);
                return 0;
            }
            value = resolved;
        }
        string_list_add((StringList *)target, value);
        if (table[entry].kind == TAG_LIST) {
            while (index + 1 < argc && argv[index + 1][0] != '-') {
                const char *next_extension = strrchr(argv[index + 1], '.');
                if (next_extension != NULL && _stricmp(next_extension, ".c") == 0) {
                    break;
                }
                string_list_add((StringList *)target, argv[++index]);
            }
        }
    }

    if (options->sources.count == 0) {
        print_no_input_error();
        return 0;
    }
    return 1;
}

static int process_unit(const char *unit_path, const char *primary_path,
                        const Options *options, SourceFiles *source_files,
                        Results *results, StringList *reachable_types)
{
    Buffer ast = {NULL, 0}, diagnostics = {NULL, 0};
    StringList macros = {0};
    Options conditional = *options;
    SourceFile *unit_source = source_files_get(source_files, unit_path);
    size_t index;
    int pass, success = 0;

    if (unit_source == NULL) {
        return 0;
    }
    memset(&conditional.defines, 0, sizeof(conditional.defines));
    /* Pass 1 parses as-is; pass 2 re-parses with every #if macro defined. */
    for (pass = 0; pass < 2; ++pass) {
        const Options *run = options;
        if (pass == 1) {
            if (!options->scan_conditionals) {
                break;
            }
            collect_conditional_macros(&source_files_get(source_files, unit_path)->contents,
                                       &macros);
            for (index = 0; index < options->defines.count; ++index) {
                string_list_add(&conditional.defines, options->defines.items[index]);
            }
            for (index = 0; index < macros.count; ++index) {
                if (!is_defined(&options->defines, macros.items[index])) {
                    string_list_add(&conditional.defines, macros.items[index]);
                }
            }
            if (conditional.defines.count <= options->defines.count) {
                break;
            }
            run = &conditional;
            free(ast.data);
            free(diagnostics.data);
            ast.data = diagnostics.data = NULL;
        }
        fprintf(stderr, "[DSCONV] %s: running Clang (%s pass)...\n", unit_path,
                pass == 0 ? "initial" : "conditional");
        fflush(stderr);
        if (!run_clang(unit_path, run, &ast, &diagnostics)) {
            goto cleanup;
        }
        fprintf(stderr, "[DSCONV] %s: extracting declarations...\n", unit_path);
        fflush(stderr);
        if (!scan_ast(&ast, &diagnostics, unit_path, primary_path, options,
                      source_files, results, reachable_types)) {
            fprintf(stderr, "Unable to extract declarations from: %s\n", unit_path);
            goto cleanup;
        }
    }
    scan_source_fallback(unit_path, primary_path,
                         &source_files_get(source_files, unit_path)->contents,
                         options, results);
    success = 1;

cleanup:
    free(ast.data);
    free(diagnostics.data);
    string_list_free(&macros);
    string_list_free(&conditional.defines);
    return success;
}

int main(int argc, char **argv)
{
    Options options = {0};
    SourceFiles source_files = {0};
    Results results = {0};
    StringList reachable_types = {0};
    StringList *inputs[2] = {&options.sources, &options.scan_headers};
    StringList *skipped[2] = {&options.skip_sources, &options.skip_headers};
    size_t pass, index;
    int status = parse_options(argc, argv, &options);

    if (status != 1) {
        return status == 2 ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    for (pass = 0; pass < 2; ++pass) {
        for (index = 0; index < inputs[pass]->count; ++index) {
            const char *path = inputs[pass]->items[index];
            if (!string_list_contains(skipped[pass], path) &&
                !process_unit(path, options.sources.items[0], &options,
                              &source_files, &results, &reachable_types)) {
                return EXIT_FAILURE;
            }
        }
    }
    print_results(&results, &options, &reachable_types);
    return EXIT_SUCCESS;
}
