#include "dsconv2_internal.h"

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
    if (options.stdin_mode) {
        add_stdin_source(&source_files, &options);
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
