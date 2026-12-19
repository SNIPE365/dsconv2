#include "dsconv2_internal.h"

SourceFile *source_files_get(SourceFiles *files, const char *path)
{
    char resolved[MAX_PATH];
    SourceFile *file;
    Buffer contents;
    size_t index;

    if (path == NULL) {
        return NULL;
    }
    for (index = 0; index < files->count; ++index) {
        if (_stricmp(files->items[index].path, path) == 0) {
            return &files->items[index];
        }
    }
    if (path[0] == '<' || !resolve_path(path, resolved)) {
        return NULL;
    }
    for (index = 0; index < files->count; ++index) {
        if (_stricmp(files->items[index].path, resolved) == 0) {
            return &files->items[index];
        }
    }
    if (!read_file(resolved, &contents)) {
        return NULL;
    }
    file = LIST_PUSH(files);
    file->path = copy_string_range(resolved, strlen(resolved));
    file->contents = contents;
    return file;
}

void source_line_column(const Buffer *source, size_t offset, size_t *line,
                        size_t *column)
{
    size_t index;

    *line = *column = 1;
    for (index = 0; index < offset; ++index) {
        if (source->data[index] == '\n') {
            ++*line;
            *column = 1;
        } else {
            ++*column;
        }
    }
}

Result *find_parent_result(Results *results, const char *file, size_t start,
                           size_t finish)
{
    Result *parent = NULL;
    size_t index, smallest_span = SIZE_MAX;

    for (index = 0; index < results->count; ++index) {
        Result *candidate = &results->items[index];
        if ((strcmp(candidate->kind, "struct") == 0 ||
             strcmp(candidate->kind, "union") == 0) &&
            _stricmp(candidate->file, file) == 0 && candidate->start < start &&
            candidate->finish >= finish &&
            candidate->finish - candidate->start < smallest_span) {
            parent = candidate;
            smallest_span = candidate->finish - candidate->start;
        }
    }
    return parent;
}

/* Records a declaration; nesting, line/column and the result tag are derived. */
void add_result(Results *results, const char *path, const char *primary_path,
                const Buffer *source, const char *kind, const char *name,
                const Result *parent, size_t start, size_t finish,
                int typedef_decl, int commented)
{
    const char *result_name = name != NULL && name[0] != '\0' ? name : "<anonymous>";
    char *parent_path = copy_string_range("", 0), *tag;
    size_t size, index, tag_number = 1;
    Result result = {0};

    if (parent != NULL) {
        size = strlen(parent->parent) + strlen(parent->name) + 2;
        parent_path = (char *)xrealloc(parent_path, size);
        snprintf(parent_path, size, "%s%s%s", parent->parent,
                 parent->parent[0] != '\0' ? "." : "", parent->name);
    }
    source_line_column(source, start, &result.line, &result.column);
    size = strlen(path) + strlen(kind) + strlen(result_name) + strlen(parent_path) + 128;
    tag = (char *)xrealloc(NULL, size);
    snprintf(tag, size, "%s|%zu:%zu|%zu-%zu|%s|%s|%s", path, result.line, result.column,
             start, finish, kind, result_name, parent_path);
    for (index = 0; index < results->count; ++index) {
        if (strcmp(results->items[index].tag, tag) == 0) {
            free(tag);
            free(parent_path);
            return;
        }
        if (_stricmp(results->items[index].file, path) == 0 &&
            results->items[index].tag_number >= tag_number) {
            tag_number = results->items[index].tag_number + 1;
        }
    }
    result.file = copy_string_range(path, strlen(path));
    result.kind = copy_string_range(kind, strlen(kind));
    result.name = copy_string_range(result_name, strlen(result_name));
    result.parent = parent_path;
    result.tag = tag;
    result.snippet = copy_string_range(source->data + start, finish - start);
    result.start = start;
    result.finish = finish;
    result.tag_number = tag_number;
    result.primary = _stricmp(path, primary_path) == 0;
    result.nested = parent != NULL;
    result.typedef_decl = typedef_decl;
    result.commented = commented;
    *LIST_PUSH(results) = result;
}
