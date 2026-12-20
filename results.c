#include "dsconv2_internal.h"

SourceFile
*source_files_get(SourceFiles *files,
                  const char *path)
{
    char *resolved;
    SourceFile *file;
    size_t index;

    if (path == NULL) {
        return NULL;
    }
    for (index = 0; index < files->count; ++index) {
        if (_stricmp(files->items[index].path, path) == 0) {
            return &files->items[index];
        }
    }
    if (path[0] == '<' || (resolved = resolve_path(path)) == NULL) {
        return NULL;
    }
    for (index = 0; index < files->count; ++index) {
        if (_stricmp(files->items[index].path, resolved) == 0) {
            free(resolved);
            return &files->items[index];
        }
    }
    {
        struct dsconv_generated_return_read_file contents_result =
            read_file(resolved);
        if (!contents_result.dsconv_value_0) {
            free(resolved);
            return NULL;
        }
        file = LIST_PUSH(files);
        file->path = resolved;
        file->contents = contents_result.dsconv_value_1;
    }
    return file;
}

(size_t,
 size_t)
source_line_column(const Buffer *source,
                   size_t offset)
{
    size_t line = 1,
           column = 1;
    size_t index;

    for (index = 0; index < offset; ++index) {
        if (source->data[index] == '\n') {
            ++line;
            column = 1;
        } else {
            ++column;
        }
    }
    return line, column;
}

Result
*find_parent_result(Results *results,
                    const char *file,
                    size_t start,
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

static size_t
declaration_end(const Buffer *source,
                size_t start,
                size_t finish)
{
    size_t index, parentheses = 0, brackets = 0, braces = 0;
    char quote = '\0';

    for (index = start; index < finish; ++index) {
        char character = source->data[index];

        if (quote != '\0') {
            if (character == '\\' && index + 1 < finish) {
                ++index;
            } else if (character == quote) {
                quote = '\0';
            }
            continue;
        }
        if (character == '/' && index + 1 < finish &&
            source->data[index + 1] == '/') {
            while (index < finish && source->data[index] != '\n') {
                ++index;
            }
            continue;
        }
        if (character == '/' && index + 1 < finish &&
            source->data[index + 1] == '*') {
            index += 2;
            while (index + 1 < finish &&
                   !(source->data[index] == '*' &&
                     source->data[index + 1] == '/')) {
                ++index;
            }
            if (index + 1 < finish) {
                ++index;
            }
            continue;
        }
        if (character == '"' || character == '\'') {
            quote = character;
        } else if (character == '(') {
            ++parentheses;
        } else if (character == ')' && parentheses > 0) {
            --parentheses;
        } else if (character == '[') {
            ++brackets;
        } else if (character == ']' && brackets > 0) {
            --brackets;
        } else if (character == '{') {
            ++braces;
        } else if (character == '}' && braces > 0) {
            --braces;
        } else if (character == '=' && parentheses == 0 && brackets == 0 &&
                   braces == 0) {
            return index;
        }
    }
    return finish;
}

/* Records a declaration; nesting, line/column and the result tag are derived. */
void
add_result(Results *results,
           const char *path,
           const char *primary_path,
           const Buffer *source,
           const char *kind,
           const char *name,
           const Result *parent,
           size_t start,
           size_t finish,
           int typedef_decl,
           int commented)
{
    const char *result_name = name != NULL && name[0] != '\0' ? name : "<anonymous>";
    char *parent_path = copy_string_range("", 0), *tag;
    size_t size, index, tag_number = 1, tag_length;
    size_t declaration_finish = declaration_end(source, start, finish);
    int pending_space = 0;
    Result result = {0};

    if (parent != NULL) {
        size = strlen(parent->parent) + strlen(parent->name) + 2;
        parent_path = (char *)xrealloc(parent_path, size);
        snprintf(parent_path, size, "%s%s%s", parent->parent,
                 parent->parent[0] != '\0' ? "." : "", parent->name);
    }
    {
        struct dsconv_generated_return_source_line_column location =
            source_line_column(source, start);
        result.line = location.dsconv_value_0;
        result.column = location.dsconv_value_1;
    }
    size = strlen(path) + strlen(kind) + strlen(result_name) +
           strlen(parent_path) + (finish - start) + 128;
    tag = (char *)xrealloc(NULL, size);
    snprintf(tag, size, "%s|%zu:%zu|%zu-%zu|%s|%s|%s", path, result.line, result.column,
             start, finish, kind, result_name, parent_path);
    tag_length = strlen(tag);
    tag[tag_length++] = '|';
    for (index = start; index < declaration_finish; ++index) {
        unsigned char character = (unsigned char)source->data[index];

        if (isspace(character)) {
            pending_space = 1;
        } else {
            if (pending_space && tag[tag_length - 1] != '|') {
                tag[tag_length++] = ' ';
            }
            tag[tag_length++] = (char)character;
            pending_space = 0;
        }
    }
    if (declaration_finish < finish) {
        tag[tag_length++] = ';';
    }
    tag[tag_length] = '\0';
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
