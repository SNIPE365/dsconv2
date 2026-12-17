#include "dsconv2_internal.h"

#ifdef _WIN32
static char *quote_windows_argument(const char *argument)
{
    size_t length = strlen(argument);
    char *quoted = (char *)malloc(length * 2 + 3);
    char *output;
    size_t slashes = 0;
    const char *input;

    if (quoted == NULL) {
        return NULL;
    }

    output = quoted;
    *output++ = '"';
    for (input = argument; *input != '\0'; ++input) {
        if (*input == '\\') {
            ++slashes;
        } else if (*input == '"') {
            while (slashes > 0) {
                *output++ = '\\';
                *output++ = '\\';
                --slashes;
            }
            slashes = 0;
            *output++ = '\\';
            *output++ = '"';
        } else {
            while (slashes > 0) {
                *output++ = '\\';
                --slashes;
            }
            slashes = 0;
            *output++ = *input;
        }
    }
    while (slashes > 0) {
        *output++ = '\\';
        *output++ = '\\';
        --slashes;
    }
    *output++ = '"';
    *output = '\0';
    return quoted;
}

static int make_temp_path(char path[MAX_PATH])
{
    char directory[MAX_PATH];
    DWORD length = GetTempPathA(MAX_PATH, directory);

    return length > 0 && length < MAX_PATH &&
           GetTempFileNameA(directory, "dsc", 0, path) != 0;
}

int run_clang(const char *input_path, const Options *options,
                     Buffer *ast, Buffer *diagnostics)
{
    char clang_path[MAX_PATH];
    char ast_path[MAX_PATH] = {0};
    char diagnostics_path[MAX_PATH] = {0};
    char *quoted_clang = NULL;
    char *quoted_input = NULL;
    char **quoted_include_dirs = NULL;
    char **quoted_defines = NULL;
    char *command_line = NULL;
    char *command_cursor;
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    SECURITY_ATTRIBUTES security;
    HANDLE ast_file = INVALID_HANDLE_VALUE;
    HANDLE diagnostics_file = INVALID_HANDLE_VALUE;
    DWORD clang_path_length;
    size_t command_length;
    size_t index;
    int success = 0;

    clang_path_length =
        SearchPathA(NULL, "clang.exe", NULL, MAX_PATH, clang_path, NULL);
    if (clang_path_length == 0 || clang_path_length >= MAX_PATH) {
        const char *program_files = getenv("ProgramW6432");
        int written = program_files != NULL
                          ? snprintf(clang_path, sizeof(clang_path),
                                     "%s\\LLVM\\bin\\clang.exe", program_files)
                          : -1;
        if (program_files == NULL) {
            program_files = getenv("ProgramFiles");
            written = program_files != NULL
                          ? snprintf(clang_path, sizeof(clang_path),
                                     "%s\\LLVM\\bin\\clang.exe", program_files)
                          : -1;
        }
        if (written < 0 || (size_t)written >= sizeof(clang_path) ||
            GetFileAttributesA(clang_path) == INVALID_FILE_ATTRIBUTES) {
            fprintf(stderr,
                    "Unable to find clang.exe on PATH or in the standard "
                    "LLVM install directory.\n");
            return 0;
        }
    }
    if (!make_temp_path(ast_path) || !make_temp_path(diagnostics_path)) {
        fprintf(stderr, "Unable to create temporary files for Clang output.\n");
        if (ast_path[0] != '\0') {
            DeleteFileA(ast_path);
        }
        if (diagnostics_path[0] != '\0') {
            DeleteFileA(diagnostics_path);
        }
        return 0;
    }

    quoted_clang = quote_windows_argument(clang_path);
    quoted_input = quote_windows_argument(input_path);
    if (quoted_clang == NULL || quoted_input == NULL) {
        fprintf(stderr, "Unable to allocate Clang command line.\n");
        goto cleanup;
    }

    command_length = strlen(quoted_clang) + strlen(quoted_input) + 64;
    if (options->include_dirs.count > 0) {
        quoted_include_dirs = (char **)calloc(
            options->include_dirs.count, sizeof(*quoted_include_dirs));
        if (quoted_include_dirs == NULL) {
            fprintf(stderr, "Unable to allocate Clang include arguments.\n");
            goto cleanup;
        }
        for (index = 0; index < options->include_dirs.count; ++index) {
            size_t argument_length;
            quoted_include_dirs[index] =
                quote_windows_argument(options->include_dirs.items[index]);
            if (quoted_include_dirs[index] == NULL) {
                fprintf(stderr, "Unable to allocate Clang include argument.\n");
                goto cleanup;
            }
            argument_length = strlen(quoted_include_dirs[index]);
            if (command_length > SIZE_MAX - 4 ||
                argument_length > SIZE_MAX - command_length - 4) {
                fprintf(stderr, "Clang command line is too long.\n");
                goto cleanup;
            }
            command_length += argument_length + 4;
        }
    }
    if (options->defines.count > 0) {
        quoted_defines =
            (char **)calloc(options->defines.count, sizeof(*quoted_defines));
        if (quoted_defines == NULL) {
            fprintf(stderr, "Unable to allocate Clang define arguments.\n");
            goto cleanup;
        }
        for (index = 0; index < options->defines.count; ++index) {
            size_t argument_length;
            quoted_defines[index] =
                quote_windows_argument(options->defines.items[index]);
            if (quoted_defines[index] == NULL) {
                fprintf(stderr, "Unable to allocate Clang define argument.\n");
                goto cleanup;
            }
            argument_length = strlen(quoted_defines[index]);
            if (command_length > SIZE_MAX - 4 ||
                argument_length > SIZE_MAX - command_length - 4) {
                fprintf(stderr, "Clang command line is too long.\n");
                goto cleanup;
            }
            command_length += argument_length + 4;
        }
    }

    command_line = (char *)malloc(command_length);
    if (command_line == NULL) {
        fprintf(stderr, "Unable to allocate Clang command line.\n");
        goto cleanup;
    }
    command_cursor = command_line;
    command_cursor += sprintf(
        command_cursor, "%s -x c -Xclang -ast-dump=json -fsyntax-only",
        quoted_clang);
    for (index = 0; index < options->include_dirs.count; ++index) {
        command_cursor += sprintf(command_cursor, " -I %s",
                                  quoted_include_dirs[index]);
    }
    for (index = 0; index < options->defines.count; ++index) {
        command_cursor += sprintf(command_cursor, " -D %s",
                                  quoted_defines[index]);
    }
    sprintf(command_cursor, " %s", quoted_input);

    security.nLength = sizeof(security);
    security.lpSecurityDescriptor = NULL;
    security.bInheritHandle = TRUE;
    ast_file = CreateFileA(ast_path, GENERIC_WRITE, FILE_SHARE_READ, &security,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    diagnostics_file =
        CreateFileA(diagnostics_path, GENERIC_WRITE, FILE_SHARE_READ, &security,
                    CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (ast_file == INVALID_HANDLE_VALUE ||
        diagnostics_file == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Unable to open temporary files for Clang output.\n");
        goto cleanup;
    }

    memset(&startup, 0, sizeof(startup));
    memset(&process, 0, sizeof(process));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = ast_file;
    startup.hStdError = diagnostics_file;

    if (!CreateProcessA(clang_path, command_line, NULL, NULL, TRUE,
                        CREATE_NO_WINDOW, NULL, NULL, &startup, &process)) {
        fprintf(stderr, "Unable to start clang.exe (Windows error %lu).\n",
                (unsigned long)GetLastError());
        goto cleanup;
    }
    CloseHandle(ast_file);
    ast_file = INVALID_HANDLE_VALUE;
    CloseHandle(diagnostics_file);
    diagnostics_file = INVALID_HANDLE_VALUE;

    if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0) {
        fprintf(stderr, "Unable to wait for Clang to finish (Windows error %lu).\n",
                (unsigned long)GetLastError());
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        goto cleanup;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    if (!read_file(ast_path, ast) ||
        !read_file(diagnostics_path, diagnostics)) {
        goto cleanup;
    }
    if (ast->length == 0 ||
        strstr(ast->data, "\"kind\": \"TranslationUnitDecl\"") == NULL) {
        fprintf(stderr,
                "[DSCONV] Clang did not emit a usable translation-unit AST.\n");
        goto cleanup;
    }
    success = 1;

cleanup:
    if (ast_file != INVALID_HANDLE_VALUE) {
        CloseHandle(ast_file);
    }
    if (diagnostics_file != INVALID_HANDLE_VALUE) {
        CloseHandle(diagnostics_file);
    }
    if (ast_path[0] != '\0') {
        DeleteFileA(ast_path);
    }
    if (diagnostics_path[0] != '\0') {
        DeleteFileA(diagnostics_path);
    }
    free(quoted_clang);
    free(quoted_input);
    if (quoted_include_dirs != NULL) {
        for (index = 0; index < options->include_dirs.count; ++index) {
            free(quoted_include_dirs[index]);
        }
        free(quoted_include_dirs);
    }
    if (quoted_defines != NULL) {
        for (index = 0; index < options->defines.count; ++index) {
            free(quoted_defines[index]);
        }
        free(quoted_defines);
    }
    free(command_line);
    return success;
}
#else
#error This initial Clang runner currently supports Windows only.
#endif

