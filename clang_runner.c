#include "dsconv2_internal.h"

static char
*append(char *command,
        const char *text)
{
    size_t length = strlen(command);
    command = (char *)xrealloc(command, length + strlen(text) + 1);
    strcpy(command + length, text);
    return command;
}

/* Appends `prefix` and then `argument` quoted for CreateProcess. */
static char
*add_argument(char *command,
              const char *prefix,
              const char *argument)
{
    size_t length, slashes = 0;

    command = append(command, prefix);
    length = strlen(command);
    command = (char *)xrealloc(command, length + strlen(argument) * 2 + 3);
    command[length++] = '"';
    for (; *argument != '\0'; ++argument) {
        if (*argument == '\\') {
            ++slashes;
            continue;
        }
        if (*argument == '"') {
            slashes = slashes * 2 + 1;
        }
        for (; slashes > 0; --slashes) {
            command[length++] = '\\';
        }
        command[length++] = *argument;
    }
    for (slashes *= 2; slashes > 0; --slashes) {
        command[length++] = '\\';
    }
    command[length++] = '"';
    command[length] = '\0';
    return command;
}

(int,
 Buffer,
 Buffer) run_clang(const char *input_path,
                  const Options *options,
                  const Buffer *stdin_source)
{
    Buffer ast = {NULL, 0},
                  diagnostics = {NULL, 0};

    char clang_path[MAX_PATH],
         temp_path[2][MAX_PATH] = {{0}, {0}};

    HANDLE output[2] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};

    HANDLE stdin_pipe[2] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};

    SECURITY_ATTRIBUTES security = {sizeof(security), NULL, TRUE};

    DWORD length = SearchPathA(NULL, "clang.exe", NULL, MAX_PATH, clang_path, NULL);

    STARTUPINFOA startup;

    PROCESS_INFORMATION process;

    char *command = NULL;

    size_t index;

    int waited,
        success = 0,
        input_written = 1;

    if (length == 0 || length >= MAX_PATH) {
        const char *program_files = getenv("ProgramW6432");
        if (program_files == NULL) {
            program_files = getenv("ProgramFiles");
        }
        if (program_files == NULL ||
            (size_t)snprintf(clang_path, sizeof(clang_path),
                             "%s\\LLVM\\bin\\clang.exe", program_files) >=
                sizeof(clang_path) ||
            GetFileAttributesA(clang_path) == INVALID_FILE_ATTRIBUTES) {
            fprintf(stderr, "Unable to find clang.exe on PATH or in the standard "
                            "LLVM install directory.\n");
            return 0, (Buffer){NULL, 0}, (Buffer){NULL, 0};
        }
    }
    for (index = 0; index < 2; ++index) {
        char directory[MAX_PATH];
        length = GetTempPathA(MAX_PATH, directory);
        if (length == 0 || length >= MAX_PATH ||
            GetTempFileNameA(directory, "dsc", 0, temp_path[index]) == 0) {
            fprintf(stderr, "Unable to create temporary files for Clang output.\n");
            goto cleanup;
        }
    }

    command = add_argument(copy_string_range("", 0), "", clang_path);
    command = append(command, " -x c -Xclang -ast-dump=json -fsyntax-only");
    for (index = 0; index < options->include_dirs.count; ++index) {
        command = add_argument(command, " -I ", options->include_dirs.items[index]);
    }
    for (index = 0; index < options->defines.count; ++index) {
        command = add_argument(command, " -D ", options->defines.items[index]);
    }
    command = add_argument(command, " ", stdin_source != NULL ? "-" : input_path);

    for (index = 0; index < 2; ++index) {
        output[index] = CreateFileA(temp_path[index], GENERIC_WRITE, FILE_SHARE_READ,
                                    &security, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_TEMPORARY, NULL);
    }
    if (output[0] == INVALID_HANDLE_VALUE || output[1] == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Unable to open temporary files for Clang output.\n");
        goto cleanup;
    }
    if (stdin_source != NULL &&
        (!CreatePipe(&stdin_pipe[0], &stdin_pipe[1], &security, 0) ||
         !SetHandleInformation(stdin_pipe[1], HANDLE_FLAG_INHERIT, 0))) {
        fprintf(stderr, "Unable to create a pipe for Clang input (Windows error %lu).\n",
                (unsigned long)GetLastError());
        goto cleanup;
    }

    memset(&startup, 0, sizeof(startup));
    memset(&process, 0, sizeof(process));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = stdin_source != NULL ? stdin_pipe[0]
                                             : GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = output[0];
    startup.hStdError = output[1];
    if (!CreateProcessA(clang_path, command, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, NULL, &startup, &process)) {
        fprintf(stderr, "Unable to start clang.exe (Windows error %lu).\n",
                (unsigned long)GetLastError());
        goto cleanup;
    }
    for (index = 0; index < 2; ++index) {
        CloseHandle(output[index]);
        output[index] = INVALID_HANDLE_VALUE;
    }
    if (stdin_pipe[0] != INVALID_HANDLE_VALUE) {
        CloseHandle(stdin_pipe[0]);
        stdin_pipe[0] = INVALID_HANDLE_VALUE;
    }
    if (stdin_pipe[1] != INVALID_HANDLE_VALUE) {
        size_t offset = 0;
        while (offset < stdin_source->length) {
            size_t remaining = stdin_source->length - offset;
            DWORD amount = remaining > 0x40000000u ? 0x40000000u : (DWORD)remaining;
            DWORD written = 0;
            if (!WriteFile(stdin_pipe[1], stdin_source->data + offset, amount,
                           &written, NULL) ||
                written == 0) {
                fprintf(stderr, "Unable to send source text to Clang (Windows error %lu).\n",
                        (unsigned long)GetLastError());
                input_written = 0;
                break;
            }
            offset += written;
        }
        CloseHandle(stdin_pipe[1]);
        stdin_pipe[1] = INVALID_HANDLE_VALUE;
    }
    waited = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0;
    if (!waited) {
        fprintf(stderr, "Unable to wait for Clang to finish (Windows error %lu).\n",
                (unsigned long)GetLastError());
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    if (!waited || !input_written) {
        goto cleanup;
    }
    {
        struct dsconv_generated_return_read_file ast_result =
            read_file(temp_path[0]);
        struct dsconv_generated_return_read_file diagnostics_result;

        if (!ast_result.dsconv_value_0) {
            goto cleanup;
        }
        ast = ast_result.dsconv_value_1;
        diagnostics_result = read_file(temp_path[1]);
        if (!diagnostics_result.dsconv_value_0) {
            goto cleanup;
        }
        diagnostics = diagnostics_result.dsconv_value_1;
    }
    if (ast.length == 0 ||
        strstr(ast.data, "\"kind\": \"TranslationUnitDecl\"") == NULL) {
        fprintf(stderr, "[DSCONV] Clang did not emit a usable translation-unit AST.\n");
        goto cleanup;
    }
    success = 1;

cleanup:
    for (index = 0; index < 2; ++index) {
        if (output[index] != INVALID_HANDLE_VALUE) {
            CloseHandle(output[index]);
        }
        if (stdin_pipe[index] != INVALID_HANDLE_VALUE) {
            CloseHandle(stdin_pipe[index]);
        }
        if (temp_path[index][0] != '\0') {
            DeleteFileA(temp_path[index]);
        }
    }
    free(command);
    return success, ast, diagnostics;
}
