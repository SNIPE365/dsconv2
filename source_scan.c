#include "dsconv2_internal.h"

int has_array_declarator(const Buffer *source, size_t start,
                                size_t finish, const char *name)
{
    size_t name_length;
    size_t offset;

    if (name == NULL || name[0] == '\0' || name[0] == '<') {
        return 0;
    }
    name_length = strlen(name);
    if (finish > source->length || start > finish ||
        name_length > finish - start) {
        return 0;
    }
    for (offset = start; offset + name_length <= finish; ++offset) {
        size_t after;
        if (memcmp(source->data + offset, name, name_length) != 0 ||
            (offset > start &&
             (isalnum((unsigned char)source->data[offset - 1]) ||
              source->data[offset - 1] == '_')) ||
            (offset + name_length < finish &&
             (isalnum((unsigned char)source->data[offset + name_length]) ||
              source->data[offset + name_length] == '_'))) {
            continue;
        }
        after = offset + name_length;
        for (;;) {
            while (after < finish &&
                   isspace((unsigned char)source->data[after])) {
                ++after;
            }
            if (after + 1 < finish && source->data[after] == '/' &&
                source->data[after + 1] == '*') {
                after += 2;
                while (after + 1 < finish &&
                       !(source->data[after] == '*' &&
                         source->data[after + 1] == '/')) {
                    ++after;
                }
                if (after + 1 < finish) {
                    after += 2;
                    continue;
                }
            }
            if (after + 1 < finish && source->data[after] == '/' &&
                source->data[after + 1] == '/') {
                while (after < finish && source->data[after] != '\n') {
                    ++after;
                }
                continue;
            }
            break;
        }
        return after < finish && source->data[after] == '[';
    }
    return 0;
}

static const char *skip_line_trivia(const char *cursor, const char *line_end)
{
    for (;;) {
        while (cursor < line_end && isspace((unsigned char)*cursor)) {
            ++cursor;
        }
        if (cursor + 1 < line_end && cursor[0] == '/' && cursor[1] == '/') {
            return line_end;
        }
        if (cursor + 1 < line_end && cursor[0] == '/' && cursor[1] == '*') {
            cursor += 2;
            while (cursor + 1 < line_end &&
                   !(cursor[0] == '*' && cursor[1] == '/')) {
                ++cursor;
            }
            if (cursor + 1 >= line_end) {
                return line_end;
            }
            cursor += 2;
            continue;
        }
        return cursor;
    }
}

static int is_statement_keyword(const char *start, size_t length)
{
    static const char *keywords[] = {
        "if",       "else",    "for",      "while", "do",      "switch",
        "case",     "default", "return",   "goto",  "break",   "continue",
        "sizeof"
    };
    size_t index;

    for (index = 0; index < sizeof(keywords) / sizeof(keywords[0]); ++index) {
        if (strlen(keywords[index]) == length &&
            strncmp(start, keywords[index], length) == 0) {
            return 1;
        }
    }
    return 0;
}

static int parse_line_array_declaration(
    const char *line_start, const char *line_end, const char **declaration_start,
    const char **name_start, const char **name_end, const char **declaration_end,
    int *has_pointer)
{
    const char *cursor = skip_line_trivia(line_start, line_end);
    const char *last_identifier_start = NULL;
    const char *last_identifier_end = NULL;
    const char *first_identifier_end;
    size_t identifier_count = 0;
    size_t bracket_depth;

    if (cursor == line_end || *cursor == '#') {
        return 0;
    }
    *declaration_start = cursor;
    if (!is_identifier_start(*cursor)) {
        return 0;
    }
    first_identifier_end = cursor + 1;
    while (first_identifier_end < line_end &&
           is_identifier_part(*first_identifier_end)) {
        ++first_identifier_end;
    }
    if (is_statement_keyword(
            cursor, (size_t)(first_identifier_end - cursor))) {
        return 0;
    }

    for (;;) {
        cursor = skip_line_trivia(cursor, line_end);
        if (cursor < line_end && *cursor == '*') {
            *has_pointer = 1;
            ++cursor;
            continue;
        }
        if (cursor >= line_end || !is_identifier_start(*cursor)) {
            return 0;
        }
        last_identifier_start = cursor++;
        while (cursor < line_end && is_identifier_part(*cursor)) {
            ++cursor;
        }
        last_identifier_end = cursor;
        ++identifier_count;
        cursor = skip_line_trivia(cursor, line_end);
        if (cursor < line_end && *cursor == '*') {
            *has_pointer = 1;
            ++cursor;
            continue;
        }
        if (cursor < line_end && is_identifier_start(*cursor)) {
            continue;
        }
        if (cursor >= line_end || *cursor != '[' || identifier_count < 2) {
            return 0;
        }
        *name_start = last_identifier_start;
        *name_end = last_identifier_end;
        do {
            bracket_depth = 0;
            while (cursor < line_end) {
                if (*cursor == '[') {
                    ++bracket_depth;
                } else if (*cursor == ']') {
                    if (bracket_depth == 0) {
                        return 0;
                    }
                    --bracket_depth;
                    if (bracket_depth == 0) {
                        ++cursor;
                        break;
                    }
                }
                ++cursor;
            }
            if (bracket_depth != 0) {
                return 0;
            }
            cursor = skip_line_trivia(cursor, line_end);
        } while (cursor < line_end && *cursor == '[');

        if (cursor < line_end && *cursor == '=') {
            while (cursor < line_end && *cursor != ';') {
                ++cursor;
            }
        }
        if (cursor >= line_end || *cursor != ';') {
            return 0;
        }
        *declaration_end = cursor + 1;
        return 1;
    }
}

static int scan_source_array_declarations(
    const char *path, const char *primary_path, const Buffer *source,
    const Options *options, Results *results, int commented)
{
    const char *line = source->data;
    const char *source_end = source->data + source->length;
    size_t conditional_depth = 0;

    while (line < source_end) {
        const char *line_end = memchr(line, '\n', (size_t)(source_end - line));
        const char *cursor;
        const char *declaration_start;
        const char *name_start;
        const char *name_end;
        const char *declaration_end;
        char *name;
        char *parent_path;
        Result *parent;
        size_t start_offset;
        size_t finish_offset;
        size_t line_number;
        size_t column;
        int has_pointer = 0;

        if (line_end == NULL) {
            line_end = source_end;
        }
        cursor = skip_line_trivia(line, line_end);
        if (cursor < line_end && *cursor == '#') {
            const char *directive = ++cursor;
            while (cursor < line_end && isspace((unsigned char)*cursor)) {
                ++cursor;
            }
            directive = cursor;
            while (cursor < line_end && isalpha((unsigned char)*cursor)) {
                ++cursor;
            }
            if ((size_t)(cursor - directive) == 2 &&
                strncmp(directive, "if", 2) == 0) {
                ++conditional_depth;
            } else if (((size_t)(cursor - directive) == 5 &&
                        strncmp(directive, "ifdef", 5) == 0) ||
                       ((size_t)(cursor - directive) == 6 &&
                        strncmp(directive, "ifndef", 6) == 0)) {
                ++conditional_depth;
            } else if ((size_t)(cursor - directive) == 5 &&
                       strncmp(directive, "endif", 5) == 0 &&
                       conditional_depth > 0) {
                --conditional_depth;
            }
        } else if ((conditional_depth == 0 || options->scan_conditionals) &&
                   parse_line_array_declaration(
                       line, line_end, &declaration_start, &name_start,
                       &name_end, &declaration_end, &has_pointer)) {
            start_offset = (size_t)(declaration_start - source->data);
            finish_offset = (size_t)(declaration_end - source->data);
            name = copy_string_range(name_start,
                                     (size_t)(name_end - name_start));
            parent = find_parent_result(results, path, start_offset,
                                        finish_offset);
            parent_path = build_parent_path(parent);
            if (name == NULL || parent_path == NULL ||
                !source_line_column(source, start_offset, &line_number,
                                    &column)) {
                free(name);
                free(parent_path);
                return 0;
            }
            if (!result_add(results, path,
                            has_pointer ? "pointer-array" : "array", name,
                            parent_path, start_offset, finish_offset,
                            line_number, column,
                            source->data + start_offset,
                            finish_offset - start_offset,
                            _stricmp(path, primary_path) == 0,
                            parent != NULL, 0, commented)) {
                free(name);
                free(parent_path);
                return 0;
            }
            free(name);
            free(parent_path);
        }
        line = line_end + (line_end < source_end);
    }
    return 1;
}

static int build_source_views(const Buffer *source, Buffer *code,
                              Buffer *comments)
{
    size_t index = 0;

    code->data = (char *)malloc(source->length + 1);
    comments->data = (char *)malloc(source->length + 1);
    if (code->data == NULL || comments->data == NULL) {
        free(code->data);
        free(comments->data);
        code->data = NULL;
        comments->data = NULL;
        return 0;
    }
    code->length = source->length;
    comments->length = source->length;
    for (index = 0; index < source->length; ++index) {
        char character = source->data[index];
        code->data[index] =
            character == '\n' || character == '\r' ? character : ' ';
        comments->data[index] =
            character == '\n' || character == '\r' ? character : ' ';
    }
    code->data[source->length] = '\0';
    comments->data[source->length] = '\0';

    index = 0;
    while (index < source->length) {
        char character = source->data[index];

        if (character == '"' || character == '\'') {
            char quote = character;
            code->data[index++] = character;
            while (index < source->length) {
                character = source->data[index];
                code->data[index++] = character;
                if (character == '\\' && index < source->length) {
                    code->data[index] = source->data[index];
                    ++index;
                } else if (character == quote) {
                    break;
                }
            }
        } else if (index + 1 < source->length &&
                   character == '/' && source->data[index + 1] == '/') {
            size_t body_start = index + 2;
            size_t body_end = body_start;
            while (body_end < source->length &&
                   source->data[body_end] != '\n') {
                ++body_end;
            }
            memcpy(comments->data + body_start, source->data + body_start,
                   body_end - body_start);
            index = body_end;
        } else if (index + 1 < source->length &&
                   character == '/' && source->data[index + 1] == '*') {
            size_t body_start = index + 2;
            size_t body_end = body_start;
            size_t line_start;
            while (body_end + 1 < source->length &&
                   !(source->data[body_end] == '*' &&
                     source->data[body_end + 1] == '/')) {
                ++body_end;
            }
            if (body_end + 1 >= source->length) {
                body_end = source->length;
                index = source->length;
            } else {
                index = body_end + 2;
            }
            memcpy(comments->data + body_start, source->data + body_start,
                   body_end - body_start);
            line_start = body_start;
            while (line_start < body_end) {
                size_t line_end = line_start;
                size_t decoration;
                while (line_end < body_end &&
                       source->data[line_end] != '\n') {
                    ++line_end;
                }
                decoration = line_start;
                while (decoration < line_end &&
                       isspace((unsigned char)source->data[decoration])) {
                    ++decoration;
                }
                if (decoration + 1 < line_end &&
                    source->data[decoration] == '*' &&
                    isspace((unsigned char)source->data[decoration + 1])) {
                    comments->data[decoration] = ' ';
                }
                line_start = line_end + (line_end < body_end);
            }
        } else {
            code->data[index] = character;
            ++index;
        }
    }
    return 1;
}

static int token_is(const char *token, size_t length, const char *expected)
{
    return strlen(expected) == length &&
           strncmp(token, expected, length) == 0;
}

static int scan_comment_aggregates(const char *path, const char *primary_path,
                                   const Buffer *source, Results *results)
{
    const char *line = source->data;
    const char *source_end = source->data + source->length;

    while (line < source_end) {
        const char *line_end = memchr(line, '\n', (size_t)(source_end - line));
        const char *cursor;
        const char *declaration_start;
        const char *keyword;
        const char *tag_start = NULL;
        const char *tag_end = NULL;
        const char *open_brace;
        const char *close_brace;
        const char *semicolon;
        const char *scan;
        size_t brace_depth = 0;
        size_t start_offset;
        size_t finish_offset;
        size_t line_number;
        size_t column;
        char *name = NULL;
        char *parent_path = NULL;
        const char *aggregate_kind = NULL;
        size_t aggregate_kind_length = 0;
        Result *parent;

        if (line_end == NULL) {
            line_end = source_end;
        }
        cursor = skip_line_trivia(line, line_end);
        declaration_start = cursor;
        if (cursor < line_end &&
            token_is(cursor, 7, "typedef") &&
            !is_identifier_part(cursor[7])) {
            cursor = skip_line_trivia(cursor + 7, line_end);
        }
        if (cursor + 6 <= line_end && token_is(cursor, 6, "struct") &&
            (cursor + 6 == line_end || !is_identifier_part(cursor[6]))) {
            aggregate_kind = "struct";
            aggregate_kind_length = 6;
        } else if (cursor + 5 <= line_end &&
                   token_is(cursor, 5, "union") &&
                   (cursor + 5 == line_end ||
                    !is_identifier_part(cursor[5]))) {
            aggregate_kind = "union";
            aggregate_kind_length = 5;
        } else if (cursor + 4 <= line_end &&
                   token_is(cursor, 4, "enum") &&
                   (cursor + 4 == line_end ||
                    !is_identifier_part(cursor[4]))) {
            aggregate_kind = "enum";
            aggregate_kind_length = 4;
        }
        if (aggregate_kind == NULL) {
            line = line_end + (line_end < source_end);
            continue;
        }
        keyword = cursor;
        cursor = skip_line_trivia(keyword + aggregate_kind_length, source_end);
        if (cursor < source_end && is_identifier_start(*cursor)) {
            tag_start = cursor++;
            while (cursor < source_end && is_identifier_part(*cursor)) {
                ++cursor;
            }
            tag_end = cursor;
            cursor = skip_line_trivia(cursor, source_end);
        }
        if (cursor >= source_end || *cursor != '{') {
            line = line_end + (line_end < source_end);
            continue;
        }
        open_brace = cursor;
        for (scan = open_brace; scan < source_end; ++scan) {
            if (*scan == '"' || *scan == '\'') {
                char quote = *scan++;
                while (scan < source_end) {
                    if (*scan == '\\' && scan + 1 < source_end) {
                        scan += 2;
                    } else if (*scan++ == quote) {
                        break;
                    }
                }
                if (scan >= source_end) {
                    break;
                }
                --scan;
            } else if (*scan == '{') {
                ++brace_depth;
            } else if (*scan == '}' && --brace_depth == 0) {
                break;
            }
        }
        if (scan >= source_end || *scan != '}') {
            line = line_end + (line_end < source_end);
            continue;
        }
        close_brace = scan;
        semicolon = close_brace + 1;
        while (semicolon < source_end &&
               isspace((unsigned char)*semicolon)) {
            ++semicolon;
        }
        while (semicolon < source_end && *semicolon != ';') {
            if (!is_identifier_part(*semicolon) && *semicolon != '*' &&
                *semicolon != ',' && !isspace((unsigned char)*semicolon)) {
                break;
            }
            ++semicolon;
        }
        if (semicolon >= source_end || *semicolon != ';') {
            line = line_end + (line_end < source_end);
            continue;
        }

        start_offset = (size_t)(declaration_start - source->data);
        finish_offset = (size_t)(semicolon + 1 - source->data);
        name = tag_start != NULL
                   ? copy_string_range(tag_start,
                                       (size_t)(tag_end - tag_start))
                   : copy_string_range("", 0);
        parent = find_parent_result(results, path, start_offset, finish_offset);
        parent_path = build_parent_path(parent);
        if (name == NULL || parent_path == NULL ||
            !source_line_column(source, start_offset, &line_number, &column) ||
            !result_add(results, path, aggregate_kind, name, parent_path,
                        start_offset, finish_offset, line_number, column,
                        source->data + start_offset,
                        finish_offset - start_offset,
                        _stricmp(path, primary_path) == 0, parent != NULL, 0,
                        1)) {
            free(name);
            free(parent_path);
            return 0;
        }
        free(name);
        free(parent_path);
        line = line_end + (line_end < source_end);
    }
    return 1;
}


int scan_source_fallback(const char *path, const char *primary_path,
                         const Buffer *source, const Options *options,
                         Results *results)
{
    Buffer code = {NULL, 0};
    Buffer comments = {NULL, 0};
    int success = 0;

    if (!build_source_views(source, &code, &comments)) {
        return 0;
    }
    if (!scan_source_array_declarations(path, primary_path, &code, options,
                                        results, 0)) {
        goto cleanup;
    }
    if (options->scan_comments &&
        (!scan_comment_aggregates(path, primary_path, &comments, results) ||
         !scan_source_array_declarations(path, primary_path, &comments, options,
                                         results, 1))) {
        goto cleanup;
    }
    success = 1;

cleanup:
    free(code.data);
    free(comments.data);
    return success;
}
