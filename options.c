#include "dsconv2_internal.h"

static int
is_fully_qualified_path(const char *path)
{
    const char *separator;

    if (strlen(path) >= 3 && isalpha((unsigned char)path[0]) && path[1] == ':' &&
        (path[2] == '\\' || path[2] == '/')) {
        return 1;
    }
    if ((path[0] == '\\' || path[0] == '/') &&
        (path[1] == '\\' || path[1] == '/')) {
        separator = strpbrk(path + 2, "\\/");
        return separator != NULL && separator > path + 2 &&
               separator[1] != '\0' && strpbrk(separator + 1, "\\/") != NULL;
    }
    return 0;
}

static int
has_source_extension(const char *path)
{
    const char *extension = strrchr(path, '.');

    return extension != NULL &&
           (_stricmp(extension, ".c") == 0 || _stricmp(extension, ".h") == 0);
}

static int
add_source_path(Options *options,
                const char *path)
{
    char *resolved;

    if (!has_source_extension(path)) {
        fprintf(stderr, "Input must be a .c or .h file: %s\n", path);
        return 0;
    }
    if ((resolved = resolve_path(path)) == NULL) {
        fprintf(stderr, "Unable to resolve input file path: %s\n", path);
        return 0;
    }
    string_list_add(&options->sources, resolved);
    free(resolved);
    return 1;
}

static int
add_source_list(Options *options,
                const char *list_path)
{
    struct dsconv_generated_return_read_file list_result =
        read_file(list_path);
    Buffer list = list_result.dsconv_value_1;

    const char *cursor, *end;
    int success = 0;

    if (!list_result.dsconv_value_0) {
        return 0;
    }
    if (memchr(list.data, '\0', list.length) != NULL) {
        fprintf(stderr, "Input list contains a NUL byte: %s\n", list_path);
        goto cleanup;
    }

    cursor = list.data;
    end = list.data + list.length;
    if (list.length >= 3 && (unsigned char)cursor[0] == 0xef &&
        (unsigned char)cursor[1] == 0xbb && (unsigned char)cursor[2] == 0xbf) {
        cursor += 3;
    }
    while (cursor < end) {
        const char *line_end = find_line_end(cursor, end);
        const char *path = cursor;
        size_t length = (size_t)(line_end - cursor);
        char *entry;

        while (length > 0 && isspace((unsigned char)*path)) {
            ++path;
            --length;
        }
        while (length > 0 && isspace((unsigned char)path[length - 1])) {
            --length;
        }
        if (length > 0) {
            entry = copy_string_range(path, length);
            if (!is_fully_qualified_path(entry)) {
                fprintf(stderr,
                        "Input list paths must be fully qualified: %s\n", entry);
                free(entry);
                goto cleanup;
            }
            if (!add_source_path(options, entry)) {
                free(entry);
                goto cleanup;
            }
            free(entry);
        }
        cursor = line_end + (line_end < end);
    }
    success = 1;

cleanup:
    free(list.data);
    return success;
}

static int
append_stdin_bytes(Buffer *source,
                   size_t *capacity,
                   const char *data,
                   size_t count)
{
    size_t needed;

    if (count > SIZE_MAX - source->length - 1) {
        fputs("Standard input is too large.\n", stderr);
        return 0;
    }
    needed = source->length + count + 1;
    if (needed > *capacity) {
        size_t new_capacity = *capacity != 0 ? *capacity : 4096;
        while (new_capacity < needed) {
            if (new_capacity > SIZE_MAX / 2) {
                new_capacity = needed;
                break;
            }
            new_capacity *= 2;
        }
        source->data = (char *)xrealloc(source->data, new_capacity);
        *capacity = new_capacity;
    }
    memcpy(source->data + source->length, data, count);
    source->length += count;
    return 1;
}

static (int,
        Buffer)
read_stdin_source(void)
{
    Buffer source = {NULL, 0};
    char chunk[4096];
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode, count;
    size_t capacity = 0, bytes_read;
    int console_input = input != INVALID_HANDLE_VALUE &&
                        GetConsoleMode(input, &mode);

    if (console_input) {
        for (;;) {
            size_t end;

            if (!ReadConsoleA(input, chunk, sizeof(chunk), &count, NULL)) {
                fprintf(stderr, "Unable to read console input (Windows error %lu).\n",
                        (unsigned long)GetLastError());
                goto failure;
            }
            if (count == 0) {
                break;
            }
            for (end = 0; end < count && (unsigned char)chunk[end] != 0x1a; ++end) {
            }
            if (!append_stdin_bytes(&source, &capacity, chunk, end)) {
                goto failure;
            }
            if (end < count) {
                break;
            }
        }
    } else {
        while ((bytes_read = fread(chunk, 1, sizeof(chunk), stdin)) > 0) {
            size_t end;

            for (end = 0; end < bytes_read &&
                          (unsigned char)chunk[end] != 0x1a; ++end) {
            }
            if (!append_stdin_bytes(&source, &capacity, chunk, end)) {
                goto failure;
            }
            if (end < bytes_read) {
                break;
            }
        }
        if (ferror(stdin)) {
            fputs("Unable to read standard input.\n", stderr);
            goto failure;
        }
    }
    if (source.data == NULL) {
        source.data = (char *)xrealloc(NULL, 1);
    }
    source.data[source.length] = '\0';
    return 1, source;

failure:
    free(source.data);
    return 0, (Buffer){NULL, 0};
}

static (int,
        int)
set_inline_stdin_source(int argc,
                        char **argv,
                        int index,
                        int expand_carets,
                        Options *options)
{
    Buffer buffer = {NULL, 0};
    size_t capacity = 0;
    size_t segment_index;
    int arguments = 0;

    while (index + 1 < argc && argv[index + 1][0] != '-' &&
           !has_source_extension(argv[index + 1])) {
        const char *text = argv[++index], *segment_start = text, *cursor = text;

        buffer.data = NULL;
        buffer.length = capacity = 0;
        if (expand_carets) {
            for (; *cursor != '\0'; ++cursor) {
                if (*cursor == '^') {
                    if (!append_stdin_bytes(&buffer, &capacity, segment_start,
                                            (size_t)(cursor - segment_start)) ||
                        !append_stdin_bytes(&buffer, &capacity, "\n", 1)) {
                        goto failure;
                    }
                    segment_start = cursor + 1;
                }
            }
        }
        if (!append_stdin_bytes(&buffer, &capacity, segment_start,
                                strlen(segment_start))) {
            goto failure;
        }
        buffer.data[buffer.length] = '\0';
        *LIST_PUSH(&options->stdin_segments) = buffer;
        buffer.data = NULL;
        ++arguments;
    }
    if (arguments == 0) {
        return 0, index;
    }
    return 1, index;

failure:
    free(buffer.data);
    for (segment_index = 0; segment_index < options->stdin_segments.count;
         ++segment_index) {
        free(options->stdin_segments.items[segment_index].data);
    }
    free(options->stdin_segments.items);
    memset(&options->stdin_segments, 0, sizeof(options->stdin_segments));
    return 0, index;
}

static int
stdin_is_console(void)
{
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;

    return input != INVALID_HANDLE_VALUE && GetConsoleMode(input, &mode);
}

static void
prompt_for_interactive_input(void)
{
    if (stdin_is_console()) {
        fputs("Enter C source; press Ctrl+Z, then Enter to finish:\n", stderr);
        fflush(stderr);
    }
}

static void
print_no_input_error(void)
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

static void
print_usage(const char *program)
{
    fprintf(stderr,
            "Usage: %s [options] main.c|main.h [other.c|other.h ...]\n"
            "Options:\n"
            "  -all-sources              Scan all structures in each source file\n"
            "  -file-list PATH           Read fully qualified .c/.h paths from a .txt file\n"
            "  -interactive [CODE ...]   Prompt for multiline C, or scan quoted CODE separately\n"
            "  -i [CODE ...]             Read piped C, or scan quoted CODE separately (legacy alias)\n"
            "                            Use ^ inside -stdin CODE for newlines\n"
            "                            Multiple CODE arguments are labeled STDIN[1], STDIN[2], etc.\n"
            "                            Or pipe an echo block: (echo line1&echo line2)|dsconv2.exe -stdin\n"
            "                            Put source file arguments before -stdin/-interactive\n"
            "                            Source files are scanned after stdin\n"
            "                            With no source path, redirected stdin is read automatically\n"
            "  -scan-includes on|off     Scan included files (default off)\n"
            "  -include-dir PATH         Add a Clang header search directory\n"
            "  -define NAME[=VALUE]      Define a preprocessor macro for Clang\n"
            "  -scan-header PATH         Scan this included header\n"
            "  -skip-header PATH         Exclude this included header\n"
            "  -skip-source PATH         Exclude this source file\n"
            "  -skip-missing             Skip source/header files that do not exist\n"
            "  -verbose                   Show processing progress and Clang diagnostics\n"
            "  -scan-comments on|off     Scan comments (default on)\n"
            "  -scan-conditionals on|off Scan #if branches (default on)\n"
            "  -scan-nested on|off       Include nested structures (default on)\n"
            "  -include-tag TAG...       Include #N, #-N, [#N..#M], or groups: (#N #M #O)\n"
            "  -exclude-tag TAG...       Exclude #N, #-N, [#N..#M], or groups: (#N #M #O)\n"
            "Prefix any selector with filename.c: or filename.h:, e.g. filename.h:#N,\n"
            "filename.c:[#1..#-1], or filename.c:(#1 #-1). Negative numbers\n"
            "count backward within each file; #-1 is the last match.\n"
            "By default, secondary source files contribute only referenced types;\n"
            "when combined with stdin, all listed source declarations are included.\n"
            "comments, conditional branches, and nested structures are scanned;\n"
            "comment results are printed wrapped in /* ... */. Includes default\n"
            "to off and can be selected individually with -scan-header.\n"
            "Recognized kinds: struct, union, enum, array, pointer-array.\n"
            "The scanner also tags complete uppercase STRUCT definitions.\n"
            "Standalone scalar pointers are ignored. Tags include absolute path,\n"
            "location, kind, name, parent/member path, and the declaration.\n"
            "PREFIXES: (prior to the programs name)\n"
            "  <                  batch operator for user input redirection (e.g., dsconv < input.txt).\n"
            "\n"
            "SWITCHES:\n"
            "  /s                Silent mode.\n"
            "\n"
            "FLAGS:\n"
            "  -esm / -ism       External/Internal struct members.\n"
            "  -em / -im         External/Internal all members.\n"
            "  -eu / -iu         External/Internal union members.\n"
            "  -sf               Type suffixes in output (f, LL, ULL, etc.).\n"
            "  -sn [name]        Instance name (auto-detected if flag is omitted).\n"
            "  -ol [lang]        Output language(s).\n"
            "  -o [file]         Output file (default: stdout).\n"
            "  -p [file]         Log metadata file.\n"
            "  -a                Output as array.\n"
            "  -s                Output as struct.\n"
            "  -u                Output as union.\n"
            "  -e                Output as enum.\n"
            "  -etc              Explicit type casting.\n"
            "  -itc              Implicit type casting.\n"
            "  -fwd              Forward declarations in output.\n"
            "  -nrd              Normal declarations in output.\n"
            "  -g                Globally declared data structure(s).\n"
            "  -l                Locally declared data structure(s).\n"
            "  -l:FunctionName   Locally declared data structure(s) within a function.\n"
            "  [ ]               Grouping operators for input and output files.\n"
            "  .txt              Files containing lists of input files (one per line).\n"
            "  -?                Show this help.\n"
            "\n"
            "OPERATORS:\n"
            "  > [file]          Redirects STDOUT (standard output) into a file.\n"
            "  >> [file]         Redirects and appends STDOUT (standard output) into a file.\n"
            "  | [prog]          Takes STDOUT from the left program and feeds it into STDIN of the right program.\n",
            program);
}

int
parse_options(int argc,
              char **argv,
              Options *options)
{
    enum {
        FLAG,
        TOGGLE,
        LIST,
        PATH,
        TAG_LIST,
        FILE_LIST,
        STDIN_INPUT,
        INTERACTIVE_INPUT
    };
    static const struct {
        const char *name;
        size_t offset;
        int kind;
    } table[] = {
        {"-all-sources", offsetof(Options, all_sources), FLAG},
        {"-verbose", offsetof(Options, verbose), FLAG},
        {"-skip-missing", offsetof(Options, skip_missing), FLAG},
        {"-file-list", offsetof(Options, sources), FILE_LIST},
        {"-i", offsetof(Options, stdin_mode), STDIN_INPUT},
        {"-interactive", offsetof(Options, interactive_mode), INTERACTIVE_INPUT},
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
        char *resolved = NULL, *target;
        size_t entry;

        if (strcmp(argument, "-?") == 0 || strcmp(argument, "/?") == 0 ||
            strcmp(argument, "-help") == 0) {
            print_usage(argv[0]);
            return 2;
        }
        if (positional_only || argument[0] != '-') {
            if (!add_source_path(options, argument)) {
                return 0;
            }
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
        if (table[entry].kind == STDIN_INPUT ||
            table[entry].kind == INTERACTIVE_INPUT) {
            if (options->stdin_mode) {
                fputs("Only one of -i or -interactive may be specified.\n",
                      stderr);
                return 0;
            }
            options->stdin_mode = 1;
            options->interactive_mode = table[entry].kind == INTERACTIVE_INPUT;
            if (index + 1 < argc && argv[index + 1][0] != '-' &&
                !has_source_extension(argv[index + 1])) {
                struct dsconv_generated_return_set_inline_stdin_source inline_source =
                    set_inline_stdin_source(argc, argv, index,
                                            table[entry].kind == STDIN_INPUT,
                                            options);
                if (!inline_source.dsconv_value_0) {
                    return 0;
                }
                index = inline_source.dsconv_value_1;
            } else {
                if (options->interactive_mode) {
                    prompt_for_interactive_input();
                }
                struct dsconv_generated_return_read_stdin_source stdin_source =
                    read_stdin_source();
                if (!stdin_source.dsconv_value_0) {
                    return 0;
                }
                options->stdin_source = stdin_source.dsconv_value_1;
            }
            continue;
        }
        if (table[entry].kind == FILE_LIST) {
            if (index + 1 >= argc) {
                fprintf(stderr, "Option requires a value: %s\n", argument);
                return 0;
            }
            value = argv[++index];
            if ((resolved = resolve_path(value)) == NULL) {
                fprintf(stderr, "Unable to resolve input list path: %s\n", value);
                return 0;
            }
            if (!add_source_list(options, resolved)) {
                free(resolved);
                return 0;
            }
            free(resolved);
            continue;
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
            if ((resolved = resolve_path(value)) == NULL) {
                fprintf(stderr, "Unable to resolve path: %s\n", value);
                return 0;
            }
            value = resolved;
        }
        string_list_add((StringList *)target, value);
        free(resolved);
        if (table[entry].kind == TAG_LIST) {
            while (index + 1 < argc && argv[index + 1][0] != '-') {
                if (has_source_extension(argv[index + 1])) {
                    break;
                }
                string_list_add((StringList *)target, argv[++index]);
            }
        }
    }

    if (!options->stdin_mode && options->sources.count == 0) {
        if (stdin_is_console()) {
            print_no_input_error();
            return 0;
        }
        options->stdin_mode = 1;
        struct dsconv_generated_return_read_stdin_source stdin_source =
            read_stdin_source();
        if (!stdin_source.dsconv_value_0) {
            return 0;
        }
        options->stdin_source = stdin_source.dsconv_value_1;
    }
    if (options->stdin_mode && options->sources.count == 0 &&
        options->skip_sources.count > 0) {
        fputs("-skip-source cannot be used with -i.\n", stderr);
        return 0;
    }
    if (options->stdin_mode && options->stdin_source.length == 0) {
        size_t segment;

        for (segment = 0; segment < options->stdin_segments.count; ++segment) {
            if (options->stdin_segments.items[segment].length > 0) {
                break;
            }
        }
        if (segment == options->stdin_segments.count) {
            fputs("No source text was provided to -i.\n", stderr);
            return 0;
        }
    }
    return 1;
}
