#include "dsconv2_internal.h"

/* Skips whitespace and comments. In line mode a "//" comment ends the whole
   range and an unterminated block comment consumes it. */
static const char
*skip_trivia(const char *cursor,
             const char *end,
             int line_mode)
{
    for (;;) {
        while (cursor < end && isspace((unsigned char)*cursor)) {
            ++cursor;
        }
        if (cursor + 1 < end && cursor[0] == '/' && cursor[1] == '/') {
            if (line_mode) {
                return end;
            }
            while (cursor < end && *cursor != '\n') {
                ++cursor;
            }
        } else if (cursor + 1 < end && cursor[0] == '/' && cursor[1] == '*') {
            for (cursor += 2; cursor + 1 < end && !(cursor[0] == '*' && cursor[1] == '/');) {
                ++cursor;
            }
            if (cursor + 1 >= end) {
                return line_mode ? end : cursor;
            }
            cursor += 2;
        } else {
            return cursor;
        }
    }
}

typedef struct {
    const char *start, *name, *name_end, *end;
    int pointer;
} ArrayDecl;

/* Recognizes a one-line "type [*] name[N]... [= init];" array declaration. */
static (int,
        ArrayDecl)
        parse_array_declaration(const char *line,
                                const char *line_end)
{
    static const char *statements[] = {"if",    "else",  "for",   "while", "do",
                                       "switch", "case", "default", "return", "goto",
                                       "break", "continue", "sizeof"};
    const char *cursor = skip_trivia(line, line_end, 1), *word_end;
    ArrayDecl decl = {0};
    size_t identifiers = 0, depth, index;

    if (cursor == line_end || !is_identifier_start(*cursor)) {
        return 0, decl;
    }
    decl.start = cursor;
    for (word_end = cursor + 1; word_end < line_end && is_identifier_part(*word_end);) {
        ++word_end;
    }
    for (index = 0; index < sizeof(statements) / sizeof(*statements); ++index) {
        if (word_is(cursor, (size_t)(word_end - cursor), statements[index])) {
            return 0, decl;
        }
    }
    for (;;) {
        cursor = skip_trivia(cursor, line_end, 1);
        if (cursor < line_end && *cursor == '*') {
            decl.pointer = 1;
            ++cursor;
            continue;
        }
        if (cursor >= line_end || !is_identifier_start(*cursor)) {
            return 0, decl;
        }
        decl.name = cursor++;
        while (cursor < line_end && is_identifier_part(*cursor)) {
            ++cursor;
        }
        decl.name_end = cursor;
        ++identifiers;
        cursor = skip_trivia(cursor, line_end, 1);
        if (cursor < line_end && *cursor == '*') {
            decl.pointer = 1;
            ++cursor;
        } else if (cursor >= line_end || !is_identifier_start(*cursor)) {
            break;
        }
    }
    if (cursor >= line_end || *cursor != '[' || identifiers < 2) {
        return 0, decl;
    }
    do {
        for (depth = 0; cursor < line_end; ++cursor) {
            if (*cursor == '[') {
                ++depth;
            } else if (*cursor == ']' && --depth == 0) {
                ++cursor;
                break;
            }
        }
        if (depth != 0) {
            return 0, decl;
        }
        cursor = skip_trivia(cursor, line_end, 1);
    } while (cursor < line_end && *cursor == '[');
    if (cursor < line_end && *cursor == '=') {
        while (cursor < line_end && *cursor != ';') {
            ++cursor;
        }
    }
    if (cursor >= line_end || *cursor != ';') {
        return 0, decl;
    }
    decl.end = cursor + 1;
    return 1, decl;
}

static void
scan_array_declarations(const char *path,
                        const char *primary_path,
                        const Buffer *source,
                        const Options *options,
                        Results *results,
                        int commented)
{
    const char *end = source->data + source->length, *line, *line_end, *cursor, *word;
    size_t depth = 0;

    for (line = source->data; line < end; line = line_end + (line_end < end)) {
        line_end = find_line_end(line, end);
        cursor = skip_trivia(line, line_end, 1);
        if (cursor < line_end && *cursor == '#') {
            for (++cursor; cursor < line_end && isspace((unsigned char)*cursor);) {
                ++cursor;
            }
            for (word = cursor; cursor < line_end && isalpha((unsigned char)*cursor);) {
                ++cursor;
            }
            if (word_is(word, (size_t)(cursor - word), "if") ||
                word_is(word, (size_t)(cursor - word), "ifdef") ||
                word_is(word, (size_t)(cursor - word), "ifndef")) {
                ++depth;
            } else if (word_is(word, (size_t)(cursor - word), "endif") && depth > 0) {
                --depth;
            }
        } else if (depth == 0 || options->scan_conditionals) {
            struct dsconv_generated_return_parse_array_declaration parsed =
                parse_array_declaration(line, line_end);

            if (parsed.dsconv_value_0) {
                ArrayDecl decl = parsed.dsconv_value_1;
                size_t start = (size_t)(decl.start - source->data);
                size_t finish = (size_t)(decl.end - source->data);
                char *name =
                    copy_string_range(decl.name, (size_t)(decl.name_end - decl.name));

                add_result(results, path, primary_path, source,
                           decl.pointer ? "pointer-array" : "array", name,
                           find_parent_result(results, path, start, finish), start,
                           finish, 0, commented);
                free(name);
            }
        }
    }
}

/* Splits the source into a "code"
view(comments blanked) and a "comments"
   view (everything but comment text blanked); newlines are always kept. */
static (Buffer,
        Buffer)
build_source_views(const Buffer *source)
{
    Buffer code = {NULL, 0}, comments = {NULL, 0};
    const char *s = source->data;
    size_t n = source->length, index, body_start, body_end, line_start, line_end, mark;

    code.length = comments.length = n;
    code.data = (char *)xrealloc(NULL, n + 1);
    comments.data = (char *)xrealloc(NULL, n + 1);
    for (index = 0; index < n; ++index) {
        code.data[index] = comments.data[index] =
            s[index] == '\n' || s[index] == '\r' ? s[index] : ' ';
    }
    code.data[n] = comments.data[n] = '\0';

    for (index = 0; index < n;) {
        char c = s[index];

        if (c == '"' || c == '\'') {
            code.data[index++] = c;
            while (index < n) {
                char inner = code.data[index] = s[index];
                ++index;
                if (inner == '\\' && index < n) {
                    code.data[index] = s[index];
                    ++index;
                } else if (inner == c) {
                    break;
                }
            }
        } else if (c == '/' && index + 1 < n && (s[index + 1] == '/' || s[index + 1] == '*')) {
            int block = s[index + 1] == '*';

            body_start = body_end = index + 2;
            if (block) {
                while (body_end + 1 < n && !(s[body_end] == '*' && s[body_end + 1] == '/')) {
                    ++body_end;
                }
            } else {
                while (body_end < n && s[body_end] != '\n') {
                    ++body_end;
                }
            }
            if (block && body_end + 1 >= n) {
                body_end = index = n;
            } else {
                index = body_end + (block ? 2 : 0);
            }
            memcpy(comments.data + body_start, s + body_start, body_end - body_start);
            /* Blank the leading "* " that decorates block comment lines. */
            for (line_start = body_start; block && line_start < body_end;
                 line_start = line_end + (line_end < body_end)) {
                for (line_end = line_start; line_end < body_end && s[line_end] != '\n';) {
                    ++line_end;
                }
                for (mark = line_start; mark < line_end && isspace((unsigned char)s[mark]);) {
                    ++mark;
                }
                if (mark + 1 < line_end && s[mark] == '*' && isspace((unsigned char)s[mark + 1])) {
                    comments.data[mark] = ' ';
                }
            }
        } else {
            code.data[index++] = c;
        }
    }
    return code, comments;
}

/* Scans comment aggregates and the uppercase STRUCT extension in code. */
static void
scan_aggregates(const char *path,
                const char *primary_path,
                const Buffer *scan_source,
                const Buffer *source,
                const Options *options,
                Results *results,
                int commented,
                int uppercase_structs)
{
    static const char *kinds[] = {"struct", "union", "enum"};
    const char *end = scan_source->data + scan_source->length, *line, *line_end;
    size_t conditional_depth = 0;

    for (line = scan_source->data; line < end; line = line_end + (line_end < end)) {
        const char *first, *cursor, *word, *tag = NULL, *tag_end = NULL;
        const char *scan, *semicolon;
        size_t kind, length = 0, depth = 0, start, finish;
        char *name;

        line_end = find_line_end(line, end);
        first = cursor = skip_trivia(line, line_end, 1);
        if (uppercase_structs && cursor < line_end && *cursor == '#') {
            for (++cursor; cursor < line_end && isspace((unsigned char)*cursor);) {
                ++cursor;
            }
            for (word = cursor; cursor < line_end && isalpha((unsigned char)*cursor);) {
                ++cursor;
            }
            if (word_is(word, (size_t)(cursor - word), "if") ||
                word_is(word, (size_t)(cursor - word), "ifdef") ||
                word_is(word, (size_t)(cursor - word), "ifndef")) {
                ++conditional_depth;
            } else if (word_is(word, (size_t)(cursor - word), "endif") &&
                       conditional_depth > 0) {
                --conditional_depth;
            }
            continue;
        }
        if (uppercase_structs && conditional_depth > 0 &&
            !options->scan_conditionals) {
            continue;
        }
        if ((size_t)(line_end - cursor) >= 7 && word_is(cursor, 7, "typedef") &&
            (cursor + 7 == line_end || !is_identifier_part(cursor[7]))) {
            cursor = skip_trivia(cursor + 7, line_end, 1);
        }
        for (kind = 0; kind < 3; ++kind) {
            length = strlen(kinds[kind]);
            if (uppercase_structs) {
                if (kind == 0 && (size_t)(line_end - cursor) >= 6 &&
                    memcmp(cursor, "STRUCT", 6) == 0 &&
                    (cursor + 6 == line_end || !is_identifier_part(cursor[6]))) {
                    length = 6;
                    break;
                }
            } else if ((size_t)(line_end - cursor) >= length &&
                       word_is(cursor, length, kinds[kind]) &&
                       (cursor + length == line_end ||
                        !is_identifier_part(cursor[length]))) {
                break;
            }
        }
        if (kind == 3) {
            continue;
        }
        cursor = skip_trivia(cursor + length, end, 1);
        if (cursor < end && is_identifier_start(*cursor)) {
            for (tag = cursor++; cursor < end && is_identifier_part(*cursor);) {
                ++cursor;
            }
            tag_end = cursor;
            cursor = skip_trivia(cursor, end, 1);
        }
        if (cursor >= end || *cursor != '{') {
            continue;
        }
        for (scan = cursor; scan < end; ++scan) {
            if (*scan == '"' || *scan == '\'') {
                char quote = *scan++;
                while (scan < end) {
                    if (*scan == '\\' && scan + 1 < end) {
                        scan += 2;
                    } else if (*scan++ == quote) {
                        break;
                    }
                }
                if (scan >= end) {
                    break;
                }
                --scan;
            } else if (*scan == '{') {
                ++depth;
            } else if (*scan == '}' && --depth == 0) {
                break;
            }
        }
        if (scan >= end || *scan != '}') {
            continue;
        }
        for (semicolon = scan + 1; semicolon < end && isspace((unsigned char)*semicolon);) {
            ++semicolon;
        }
        while (semicolon < end && *semicolon != ';' &&
               (is_identifier_part(*semicolon) || *semicolon == '*' ||
                *semicolon == ',' || isspace((unsigned char)*semicolon))) {
            ++semicolon;
        }
        if (semicolon >= end || *semicolon != ';') {
            continue;
        }
        start = (size_t)(first - scan_source->data);
        finish = (size_t)(semicolon + 1 - scan_source->data);
        name = tag != NULL ? copy_string_range(tag, (size_t)(tag_end - tag)) : NULL;
        add_result(results, path, primary_path, source, kinds[kind], name,
                   find_parent_result(results, path, start, finish), start, finish, 0,
                   commented);
        free(name);
    }
}

void
scan_source_fallback(const char *path,
                     const char *primary_path,
                     const Buffer *source,
                     const Options *options,
                     Results *results)
{
    struct dsconv_generated_return_build_source_views views =
        build_source_views(source);
    Buffer code = views.dsconv_value_0, comments = views.dsconv_value_1;
    scan_array_declarations(path, primary_path, &code, options, results, 0);
    scan_aggregates(path, primary_path, &code, source, options, results, 0, 1);
    if (options->scan_comments) {
        scan_aggregates(path, primary_path, &comments, &comments, options, results, 1,
                        0);
        scan_array_declarations(path, primary_path, &comments, options, results, 1);
    }
    free(code.data);
    free(comments.data);
}
