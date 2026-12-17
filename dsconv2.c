#include "dsconv2_internal.h"

int read_file(const char *path, Buffer *buffer)
{
    FILE *file = fopen(path, "rb");
    long length;

    if (file == NULL) {
        fprintf(stderr, "Unable to open file: %s\n", path);
        return 0;
    }

    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fprintf(stderr, "Unable to read file: %s\n", path);
        fclose(file);
        return 0;
    }

    buffer->data = (char *)malloc((size_t)length + 1);
    if (buffer->data == NULL) {
        fprintf(stderr, "Unable to allocate memory for: %s\n", path);
        fclose(file);
        return 0;
    }

    buffer->length = fread(buffer->data, 1, (size_t)length, file);
    if (buffer->length != (size_t)length || ferror(file)) {
        fprintf(stderr, "Unable to read file: %s\n", path);
        free(buffer->data);
        buffer->data = NULL;
        fclose(file);
        return 0;
    }
    buffer->data[buffer->length] = '\0';
    fclose(file);
    return 1;
}

char *copy_string_range(const char *start, size_t length)
{
    char *copy = (char *)malloc(length + 1);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, start, length);
    copy[length] = '\0';
    return copy;
}

int string_list_add(StringList *list, const char *value)
{
    char **items;
    size_t capacity;

    if (list->count == list->capacity) {
        capacity = list->capacity == 0 ? 8 : list->capacity * 2;
        items = (char **)realloc(list->items, capacity * sizeof(*items));
        if (items == NULL) {
            return 0;
        }
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count] = copy_string_range(value, strlen(value));
    if (list->items[list->count] == NULL) {
        return 0;
    }
    ++list->count;
    return 1;
}

static int string_list_add_unique_range(StringList *list, const char *value,
                                        size_t length)
{
    char **items;
    char *copy;
    size_t index;
    size_t capacity;

    for (index = 0; index < list->count; ++index) {
        if (strlen(list->items[index]) == length &&
            strncmp(list->items[index], value, length) == 0) {
            return 1;
        }
    }

    copy = copy_string_range(value, length);
    if (copy == NULL) {
        return 0;
    }
    if (list->count == list->capacity) {
        capacity = list->capacity == 0 ? 8 : list->capacity * 2;
        items = (char **)realloc(list->items, capacity * sizeof(*items));
        if (items == NULL) {
            free(copy);
            return 0;
        }
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count++] = copy;
    return 1;
}

int is_identifier_start(char character)
{
    return isalpha((unsigned char)character) || character == '_';
}

int is_identifier_part(char character)
{
    return isalnum((unsigned char)character) || character == '_';
}

static int collect_conditional_macros(const Buffer *source,
                                     StringList *macros)
{
    const char *line = source->data;
    const char *source_end = source->data + source->length;

    while (line < source_end) {
        const char *line_end = memchr(line, '\n', (size_t)(source_end - line));
        const char *cursor;
        const char *directive_start;
        size_t directive_length;

        if (line_end == NULL) {
            line_end = source_end;
        }
        cursor = line;
        while (cursor < line_end && isspace((unsigned char)*cursor)) {
            ++cursor;
        }
        if (cursor < line_end && *cursor == '#') {
            ++cursor;
            while (cursor < line_end &&
                   isspace((unsigned char)*cursor)) {
                ++cursor;
            }
            directive_start = cursor;
            while (cursor < line_end && isalpha((unsigned char)*cursor)) {
                ++cursor;
            }
            directive_length = (size_t)(cursor - directive_start);
            if ((directive_length == 5 &&
                 strncmp(directive_start, "ifdef", directive_length) == 0) ||
                (directive_length == 6 &&
                 strncmp(directive_start, "ifndef", directive_length) == 0)) {
                while (cursor < line_end &&
                       isspace((unsigned char)*cursor)) {
                    ++cursor;
                }
                if (cursor < line_end && is_identifier_start(*cursor)) {
                    const char *macro_start = cursor++;
                    while (cursor < line_end && is_identifier_part(*cursor)) {
                        ++cursor;
                    }
                    if (!string_list_add_unique_range(
                            macros, macro_start,
                            (size_t)(cursor - macro_start))) {
                        return 0;
                    }
                }
            } else if ((directive_length == 2 &&
                        strncmp(directive_start, "if", directive_length) ==
                            0) ||
                       (directive_length == 4 &&
                        strncmp(directive_start, "elif", directive_length) ==
                            0)) {
                while (cursor < line_end) {
                    const char *macro_start;
                    size_t macro_length;
                    while (cursor < line_end &&
                           !is_identifier_start(*cursor)) {
                        if (isdigit((unsigned char)*cursor)) {
                            ++cursor;
                            while (cursor < line_end &&
                                   is_identifier_part(*cursor)) {
                                ++cursor;
                            }
                            continue;
                        }
                        ++cursor;
                    }
                    if (cursor == line_end) {
                        break;
                    }
                    macro_start = cursor++;
                    while (cursor < line_end && is_identifier_part(*cursor)) {
                        ++cursor;
                    }
                    macro_length = (size_t)(cursor - macro_start);
                    if ((macro_length != 7 ||
                         strncmp(macro_start, "defined", macro_length) != 0) &&
                        !(macro_length >= 2 && macro_start[0] == '_' &&
                          macro_start[1] == '_') &&
                        !string_list_add_unique_range(macros, macro_start,
                                                      macro_length)) {
                        return 0;
                    }
                }
            }
        }
        line = line_end + (line_end < source_end);
    }
    return 1;
}

static int define_list_contains_macro(const StringList *defines,
                                     const char *macro)
{
    size_t index;
    size_t macro_length = strlen(macro);

    for (index = 0; index < defines->count; ++index) {
        const char *equals = strchr(defines->items[index], '=');
        size_t define_length =
            equals != NULL ? (size_t)(equals - defines->items[index])
                           : strlen(defines->items[index]);
        if (define_length == macro_length &&
            strncmp(defines->items[index], macro, macro_length) == 0) {
            return 1;
        }
    }
    return 0;
}

int string_list_contains(const StringList *list, const char *value)
{
    size_t index;
    for (index = 0; index < list->count; ++index) {
        if (_stricmp(list->items[index], value) == 0) {
            return 1;
        }
    }
    return 0;
}

int resolve_path(const char *path, char resolved[MAX_PATH])
{
    DWORD length = GetFullPathNameA(path, MAX_PATH, resolved, NULL);
    return length > 0 && length < MAX_PATH;
}

static void print_usage(const char *program)
{
    fprintf(stderr,
            "Usage: %s [options] main.c [other.c ...]\n"
            "Options:\n"
            "  --all-sources             Scan all structures in each source file\n"
            "  --scan-includes on|off    Scan included files (default off)\n"
            "  --include-dir PATH        Add a Clang header search directory\n"
            "  --define NAME[=VALUE]     Define a preprocessor macro for Clang\n"
            "  --scan-header PATH        Scan this included header\n"
            "  --skip-header PATH        Exclude this included header\n"
            "  --skip-source PATH        Exclude this source file\n"
            "  --scan-comments on|off    Scan comments (default on)\n"
            "  --scan-conditionals on|off Scan #if branches (default on)\n"
            "  --scan-nested on|off      Include nested structures (default on)\n"
            "  --include-tag TAG         Include [#N] or a full result tag\n"
            "  --exclude-tag TAG         Exclude [#N] or a full result tag\n"
            "By default, secondary .c files contribute only referenced types;\n"
            "comments, conditional branches, and nested structures are scanned;\n"
            "comment results are printed wrapped in /* ... */. Includes default\n"
            "to off and can be selected individually with --scan-header.\n"
            "Recognized kinds: struct, union, enum, array, pointer-array.\n"
            "Standalone scalar pointers are ignored. Tags include absolute path,\n"
            "location, kind, name, and parent/member path.\n",
            program);
}

static int parse_options(int argc, char **argv, Options *options)
{
    int index;
    int positional_only = 0;

    options->scan_comments = 1;
    options->scan_conditionals = 1;
    options->scan_nested = 1;

    for (index = 1; index < argc; ++index) {
        const char *argument = argv[index];
        StringList *target = NULL;

        if (!positional_only && strcmp(argument, "--") == 0) {
            positional_only = 1;
            continue;
        }
        if (!positional_only && strcmp(argument, "--help") == 0) {
            print_usage(argv[0]);
            return 2;
        }
        if (!positional_only && strcmp(argument, "--all-sources") == 0) {
            options->all_sources = 1;
            continue;
        }
        if (!positional_only &&
            (strcmp(argument, "--scan-comments") == 0 ||
             strcmp(argument, "--scan-conditionals") == 0 ||
             strcmp(argument, "--scan-nested") == 0 ||
             strcmp(argument, "--scan-includes") == 0 ||
             strcmp(argument, "--all-includes") == 0)) {
            int *setting =
                strcmp(argument, "--scan-comments") == 0
                    ? &options->scan_comments
                    : strcmp(argument, "--scan-conditionals") == 0
                          ? &options->scan_conditionals
                          : strcmp(argument, "--scan-nested") == 0
                                ? &options->scan_nested
                                : &options->all_includes;
            *setting = 1;
            if (index + 1 < argc &&
                (_stricmp(argv[index + 1], "on") == 0 ||
                 _stricmp(argv[index + 1], "off") == 0)) {
                *setting = _stricmp(argv[++index], "on") == 0;
            }
            continue;
        }
        if (!positional_only && strcmp(argument, "--scan-header") == 0) {
            target = &options->scan_headers;
        } else if (!positional_only &&
                   strcmp(argument, "--include-dir") == 0) {
            target = &options->include_dirs;
        } else if (!positional_only &&
                   strcmp(argument, "--define") == 0) {
            target = &options->defines;
        } else if (!positional_only &&
                   strcmp(argument, "--skip-header") == 0) {
            target = &options->skip_headers;
        } else if (!positional_only &&
                   strcmp(argument, "--skip-source") == 0) {
            target = &options->skip_sources;
        } else if (!positional_only &&
                   strcmp(argument, "--include-tag") == 0) {
            target = &options->include_tags;
        } else if (!positional_only &&
                   strcmp(argument, "--exclude-tag") == 0) {
            target = &options->exclude_tags;
        } else if (!positional_only && argument[0] == '-') {
            fprintf(stderr, "Unknown option: %s\n", argument);
            return 0;
        }

        if (target != NULL) {
            char resolved[MAX_PATH];
            if (index + 1 >= argc) {
                fprintf(stderr, "Option requires a value: %s\n", argument);
                return 0;
            }
            ++index;
            if (target == &options->include_dirs ||
                target == &options->scan_headers ||
                target == &options->skip_headers ||
                target == &options->skip_sources) {
                if (!resolve_path(argv[index], resolved)) {
                    fprintf(stderr, "Unable to resolve path: %s\n",
                            argv[index]);
                    return 0;
                }
                if (!string_list_add(target, resolved)) {
                    fprintf(stderr, "Out of memory while parsing options.\n");
                    return 0;
                }
            } else if (!string_list_add(target, argv[index])) {
                fprintf(stderr, "Out of memory while parsing options.\n");
                return 0;
            }
            continue;
        }

        {
            char resolved[MAX_PATH];
            const char *extension = strrchr(argument, '.');
            if (extension == NULL || _stricmp(extension, ".c") != 0) {
                fprintf(stderr, "Input must be a .c file: %s\n", argument);
                return 0;
            }
            if (!resolve_path(argument, resolved)) {
                fprintf(stderr, "Unable to resolve input file path: %s\n",
                        argument);
                return 0;
            }
            if (!string_list_add(&options->sources, resolved)) {
                fprintf(stderr, "Out of memory while parsing options.\n");
                return 0;
            }
        }
    }

    if (options->sources.count == 0) {
        print_usage(argv[0]);
        return 0;
    }
    return 1;
}


static int process_unit(const char *unit_path, const char *primary_path,
                        const Options *options, SourceFiles *source_files,
                        Results *results, StringList *reachable_types)
{
    Buffer ast = {NULL, 0};
    Buffer diagnostics = {NULL, 0};
    StringList conditional_macros = {0};
    StringList conditional_defines = {0};
    SourceFile *unit_source;
    Options conditional_options;
    size_t index;
    int success = 0;

    unit_source = source_files_get(source_files, unit_path);
    if (unit_source == NULL) {
        return 0;
    }
    if (!run_clang(unit_path, options, &ast, &diagnostics)) {
        goto cleanup;
    }
    if (!scan_ast(&ast, &diagnostics, unit_path, primary_path, options,
                  source_files, results, reachable_types)) {
        fprintf(stderr, "Unable to extract declarations from: %s\n",
                unit_path);
        goto cleanup;
    }
    if (options->scan_conditionals) {
        if (!collect_conditional_macros(&unit_source->contents,
                                        &conditional_macros)) {
            fprintf(stderr,
                    "Unable to collect conditional macros from: %s\n",
                    unit_path);
            goto cleanup;
        }
        for (index = 0; index < options->defines.count; ++index) {
            if (!string_list_add(&conditional_defines,
                                 options->defines.items[index])) {
                fprintf(stderr, "Out of memory while preparing conditional scan.\n");
                goto cleanup;
            }
        }
        for (index = 0; index < conditional_macros.count; ++index) {
            const char *macro = conditional_macros.items[index];
            if (!define_list_contains_macro(&options->defines, macro) &&
                !string_list_add(&conditional_defines, macro)) {
                fprintf(stderr, "Out of memory while preparing conditional scan.\n");
                goto cleanup;
            }
        }
        if (conditional_defines.count > options->defines.count) {
            conditional_options = *options;
            conditional_options.defines = conditional_defines;
            free(ast.data);
            ast.data = NULL;
            ast.length = 0;
            free(diagnostics.data);
            diagnostics.data = NULL;
            diagnostics.length = 0;
            if (!run_clang(unit_path, &conditional_options, &ast,
                           &diagnostics)) {
                goto cleanup;
            }
            if (!scan_ast(&ast, &diagnostics, unit_path, primary_path, options,
                          source_files, results, reachable_types)) {
                fprintf(stderr, "Unable to extract declarations from: %s\n",
                        unit_path);
                goto cleanup;
            }
        }
    }
    if (!scan_source_fallback(unit_path, primary_path, &unit_source->contents,
                              options, results)) {
        fprintf(stderr, "Unable to recover array declarations from: %s\n",
                unit_path);
        goto cleanup;
    }
    success = 1;

cleanup:
    free(ast.data);
    free(diagnostics.data);
    string_list_free(&conditional_macros);
    string_list_free(&conditional_defines);
    return success;
}

static void free_results(Results *results)
{
    size_t index;
    for (index = 0; index < results->count; ++index) {
        free(results->items[index].file);
        free(results->items[index].kind);
        free(results->items[index].name);
        free(results->items[index].parent);
        free(results->items[index].tag);
        free(results->items[index].snippet);
    }
    free(results->items);
    memset(results, 0, sizeof(*results));
}

static void free_source_files(SourceFiles *files)
{
    size_t index;
    for (index = 0; index < files->count; ++index) {
        free(files->items[index].path);
        free(files->items[index].contents.data);
    }
    free(files->items);
    memset(files, 0, sizeof(*files));
}

int main(int argc, char **argv)
{
    Options options = {0};
    SourceFiles source_files = {0};
    Results results = {0};
    StringList reachable_types = {0};
    size_t index;
    int option_status;
    int result = EXIT_FAILURE;
    const char *primary_path;

    option_status = parse_options(argc, argv, &options);
    if (option_status != 1) {
        result = option_status == 2 ? EXIT_SUCCESS : EXIT_FAILURE;
        goto cleanup;
    }
    primary_path = options.sources.items[0];

    for (index = 0; index < options.sources.count; ++index) {
        const char *path = options.sources.items[index];
        if (string_list_contains(&options.skip_sources, path)) {
            continue;
        }
        if (!process_unit(path, primary_path, &options, &source_files,
                          &results, &reachable_types)) {
            goto cleanup;
        }
    }
    for (index = 0; index < options.scan_headers.count; ++index) {
        const char *path = options.scan_headers.items[index];
        if (string_list_contains(&options.skip_headers, path)) {
            continue;
        }
        if (!process_unit(path, primary_path, &options, &source_files,
                          &results, &reachable_types)) {
            goto cleanup;
        }
    }

    print_results(&results, &options, &reachable_types);
    result = EXIT_SUCCESS;

cleanup:
    string_list_free(&options.sources);
    string_list_free(&options.include_dirs);
    string_list_free(&options.defines);
    string_list_free(&options.scan_headers);
    string_list_free(&options.skip_headers);
    string_list_free(&options.skip_sources);
    string_list_free(&options.include_tags);
    string_list_free(&options.exclude_tags);
    string_list_free(&reachable_types);
    free_results(&results);
    free_source_files(&source_files);
    return result;
}
