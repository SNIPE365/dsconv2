#include "dsconv2_internal.h"

/* Collects every macro named by #ifdef/#ifndef/#if/#elif in the source. */
static void
collect_conditional_macros(const Buffer *source,
                           StringList *macros)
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

static int
is_defined(const StringList *defines,
           const char *macro)
{
    size_t index;
    for (index = 0; index < defines->count; ++index) {
        if (word_is(defines->items[index], strcspn(defines->items[index], "="), macro)) {
            return 1;
        }
    }
    return 0;
}

void
add_stdin_source(SourceFiles *source_files,
                 Options *options)
{
    size_t count = options->stdin_segments.count > 0
                       ? options->stdin_segments.count
                       : 1;
    size_t index;

    options->stdin_source_count = count;
    for (index = 0; index < count; ++index) {
        char path[32];
        char *stdin_path;
        size_t position;
        SourceFile *source = LIST_PUSH(source_files);

        if (options->stdin_segments.count == 1 ||
            options->stdin_segments.count == 0) {
            strcpy(path, "STDIN");
        } else {
            snprintf(path, sizeof(path), "STDIN[%zu]", index + 1);
        }
        source->path = copy_string_range(path, strlen(path));
        if (options->stdin_segments.count > 0) {
            source->contents = options->stdin_segments.items[index];
            options->stdin_segments.items[index].data = NULL;
        } else {
            source->contents = options->stdin_source;
            options->stdin_source.data = NULL;
            options->stdin_source.length = 0;
        }
        string_list_add(&options->sources, source->path);
        stdin_path = options->sources.items[options->sources.count - 1];
        for (position = options->sources.count - 1; position > index; --position) {
            options->sources.items[position] = options->sources.items[position - 1];
        }
        options->sources.items[index] = stdin_path;
    }
    if (options->stdin_segments.count > 0) {
        free(options->stdin_segments.items);
        memset(&options->stdin_segments, 0, sizeof(options->stdin_segments));
    }
}

int
process_unit(const char *unit_path,
             const char *primary_path,
             const Options *options,
             SourceFiles *source_files,
             Results *results,
             StringList *reachable_types)
{
    Buffer ast = {NULL, 0}, diagnostics = {NULL, 0};
    StringList macros = {0};
    Options conditional = *options;
    SourceFile *unit_source = source_files_get(source_files, unit_path);
    size_t index;
    size_t stdin_index;
    int pass, success = 0, stdin_unit = 0;

    if (unit_source == NULL) {
        return 0;
    }
    for (stdin_index = 0; stdin_index < options->stdin_source_count; ++stdin_index) {
        if (_stricmp(unit_path, options->sources.items[stdin_index]) == 0) {
            stdin_unit = 1;
            break;
        }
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
        if (options->verbose) {
            fprintf(stderr, "[DSCONV] %s: running Clang (%s pass)...\n", unit_path,
                    pass == 0 ? "initial" : "conditional");
            fflush(stderr);
        }
        {
            struct dsconv_generated_return_run_clang clang_result =
                run_clang(unit_path, run,
                          stdin_unit ? &unit_source->contents : NULL);
            ast = clang_result.dsconv_value_1;
            diagnostics = clang_result.dsconv_value_2;
            if (!clang_result.dsconv_value_0) {
                goto cleanup;
            }
        }
        if (options->verbose) {
            fprintf(stderr, "[DSCONV] %s: extracting declarations...\n", unit_path);
            fflush(stderr);
        }
        if (!scan_ast(&ast, &diagnostics, unit_path, primary_path, options,
                      source_files, results, reachable_types)) {
            fprintf(stderr, "Unable to extract declarations from: %s\n", unit_path);
            goto cleanup;
        }
    }
    if (options->verbose && diagnostics.length > 0 &&
        strstr(diagnostics.data, "error:") != NULL) {
        fprintf(stderr, "[DSCONV] Clang reported errors for %s:\n", unit_path);
        fwrite(diagnostics.data, 1, diagnostics.length, stderr);
        if (diagnostics.data[diagnostics.length - 1] != '\n') {
            fputc('\n', stderr);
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
