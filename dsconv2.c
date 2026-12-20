#include "dsconv2_internal.h"

static int
input_file_missing(const char *path)
{
    DWORD error;

    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
        return 0;
    }
    error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

int
main(int argc,
     char **argv)
{
    Options options = {0};
    SourceFiles source_files = {0};
    Results results = {0};
    StringList reachable_types = {0};
    StringList *inputs[2] = {&options.sources, &options.scan_headers};
    StringList *skipped[2] = {&options.skip_sources, &options.skip_headers};
    const char *primary_path;
    size_t pass, index;
    int status = parse_options(argc, argv, &options);

    if (status != 1) {
        return status == 2 ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (options.stdin_mode) {
        add_stdin_source(&source_files, &options);
    }
    primary_path = options.sources.count > 0 ? options.sources.items[0]
                                            : options.scan_headers.items[0];
    if (options.skip_missing) {
        int primary_found = 0;

        for (pass = 0; pass < 2 && !primary_found; ++pass) {
            for (index = 0; index < inputs[pass]->count; ++index) {
                const char *path = inputs[pass]->items[index];
                int is_stdin = pass == 0 && index < options.stdin_source_count;

                if (!string_list_contains(skipped[pass], path) &&
                    (is_stdin || !input_file_missing(path))) {
                    primary_path = path;
                    primary_found = 1;
                    break;
                }
            }
        }
    }
    for (pass = 0; pass < 2; ++pass) {
        for (index = 0; index < inputs[pass]->count; ++index) {
            const char *path = inputs[pass]->items[index];
            int is_stdin = pass == 0 && index < options.stdin_source_count;

            if (string_list_contains(skipped[pass], path)) {
                continue;
            }
            if (options.skip_missing && !is_stdin && input_file_missing(path)) {
                if (options.verbose) {
                    fprintf(stderr, "[DSCONV] Skipping missing input file: %s\n",
                            path);
                }
                continue;
            }
            if (!process_unit(path, primary_path, &options, &source_files, &results,
                              &reachable_types)) {
                return EXIT_FAILURE;
            }
        }
    }
    print_results(&results, &options, &reachable_types);
    return EXIT_SUCCESS;
}
