#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} Text;

static void
reserve(Text *text,
        size_t extra)
{
    size_t capacity = text->capacity ? text->capacity : 256;
    while (capacity < text->length + extra + 1) capacity *= 2;
    if (capacity != text->capacity) {
        text->data = (char *)realloc(text->data, capacity);
        if (!text->data) {
            fputs("out of memory\n", stderr);
            exit(EXIT_FAILURE);
        }
        text->capacity = capacity;
    }
}

static void
append_n(Text *text,
         const char *value,
         size_t length)
{
    reserve(text, length);
    memcpy(text->data + text->length, value, length);
    text->length += length;
    text->data[text->length] = '\0';
}

static void
append(Text *text,
       const char *value)
{
    append_n(text, value, strlen(value));
}

static int
ident_char(char c)
{
    return isalnum((unsigned char)c) || c == '_';
}

static const char
*skip_group(const char *p,
            const char *end,
            char open,
            char close)
{
    size_t depth = 0;
    int quote = 0;
    for (; p < end; ++p) {
        if (quote) {
            if (*p == '\\' && p + 1 < end) ++p;
            else if (*p == quote) quote = 0;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n') ++p;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
            if (p + 1 < end) ++p;
        } else if (*p == '"' || *p == '\'') quote = *p;
        else if (*p == open) ++depth;
        else if (*p == close && --depth == 0) return p + 1;
    }
    return NULL;
}

static int
split_expression(const char *begin,
                 const char *end,
                 const char ***parts_out,
                 size_t **lengths_out,
                 size_t *count_out)
{
    const char *part = begin, *p;
    const char **parts = NULL;
    size_t *lengths = NULL, count = 0, paren = 0, bracket = 0, brace = 0;
    int quote = 0;
    for (p = begin; p <= end; ++p) {
        char c = p == end ? ',' : *p;
        if (quote) {
            if (c == '\\' && p + 1 < end) ++p;
            else if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') quote = c;
        else if (p + 1 < end && c == '/' && p[1] == '/') {
            while (p < end && *p != '\n') ++p;
        } else if (p + 1 < end && c == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
            if (p + 1 < end) ++p;
        }
        else if (c == '(') ++paren;
        else if (c == ')' && paren) --paren;
        else if (c == '[') ++bracket;
        else if (c == ']' && bracket) --bracket;
        else if (c == '{') ++brace;
        else if (c == '}' && brace) --brace;
        else if (c == ',' && paren == 0 && bracket == 0 && brace == 0) {
            const char *first = part, *last = p;
            while (first < last && isspace((unsigned char)*first)) ++first;
            while (last > first && isspace((unsigned char)last[-1])) --last;
            if (first == last) {
                free(parts);
                free(lengths);
                return 0;
            }
            parts = (const char **)realloc(parts, (count + 1) * sizeof(*parts));
            lengths = (size_t *)realloc(lengths, (count + 1) * sizeof(*lengths));
            if (!parts || !lengths) {
                free(parts);
                free(lengths);
                return 0;
            }
            parts[count] = first;
            lengths[count++] = (size_t)(last - first);
            part = p + 1;
        }
    }
    *parts_out = parts;
    *lengths_out = lengths;
    *count_out = count;
    return 1;
}

static int
transform_body(const char *begin,
               const char *end,
               const char *tag,
               size_t expected,
               Text *out,
               const char *path)
{
    const char *p = begin;
    while (p < end) {
        if (*p == '"' || *p == '\'') {
            char quote = *p;
            const char *q = p + 1;
            while (q < end) {
                if (*q == '\\' && q + 1 < end) q += 2;
                else if (*q++ == quote) break;
            }
            append_n(out, p, (size_t)(q - p));
            p = q;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            const char *q = p + 2;
            while (q < end && *q != '\n') ++q;
            append_n(out, p, (size_t)(q - p));
            p = q;
        } else if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            const char *q = p + 2;
            while (q + 1 < end && !(q[0] == '*' && q[1] == '/')) ++q;
            if (q + 1 < end) q += 2;
            append_n(out, p, (size_t)(q - p));
            p = q;
        } else if (p + 6 <= end && strncmp(p, "return", 6) == 0 &&
                   (p == begin || !ident_char(p[-1])) &&
                   (p + 6 == end || !ident_char(p[6]))) {
            const char *expr = p + 6, *q = expr;
            size_t paren = 0, bracket = 0, brace = 0, count = 0, i;
            int quote = 0;
            const char **parts = NULL;
            size_t *lengths = NULL;
            while (expr < end && isspace((unsigned char)*expr)) ++expr;
            q = expr;
            for (; q < end; ++q) {
                char c = *q;
                if (quote) {
                    if (c == '\\' && q + 1 < end) ++q;
                    else if (c == quote) quote = 0;
                } else if (c == '"' || c == '\'') quote = c;
                else if (q + 1 < end && c == '/' && (q[1] == '/' || q[1] == '*')) {
                    if (q[1] == '/') {
                        while (q < end && *q != '\n') ++q;
                    } else {
                        q += 2;
                        while (q + 1 < end && !(q[0] == '*' && q[1] == '/')) ++q;
                        if (q + 1 < end) ++q;
                    }
                } else if (c == '(') ++paren;
                else if (c == ')' && paren) --paren;
                else if (c == '[') ++bracket;
                else if (c == ']' && bracket) --bracket;
                else if (c == '{') ++brace;
                else if (c == '}' && brace) --brace;
                else if (c == ';' && paren == 0 && bracket == 0 && brace == 0) break;
            }
            if (q == end) {
                fprintf(stderr, "%s: unterminated return statement\n", path);
                return 0;
            }
            if (!split_expression(expr, q, &parts, &lengths, &count) ||
                count != expected) {
                fprintf(stderr, "%s: multi-return expects %lu values, found %lu\n",
                        path, (unsigned long)expected, (unsigned long)count);
                free(parts);
                free(lengths);
                return 0;
            }
            append(out, "return (struct ");
            append(out, tag);
            append(out, "){ ");
            for (i = 0; i < count; ++i) {
                if (i) append(out, ", ");
                append(out, "(");
                append_n(out, parts[i], lengths[i]);
                append(out, ")");
            }
            append(out, " };");
            free(parts);
            free(lengths);
            p = q + 1;
        } else {
            append_n(out, p++, 1);
        }
    }
    return 1;
}

static int
process_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    Text source = {0}, output = {0};
    long length;
    const char *p, *end;
    int changed = 0;
    if (!file || fseek(file, 0, SEEK_END) != 0 ||
        (length = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0) {
        if (file) fclose(file);
        fprintf(stderr, "Cannot read %s\n", path);
        return 0;
    }
    source.data = (char *)malloc((size_t)length + 1);
    if (!source.data) {
        fclose(file);
        return 0;
    }
    source.length = fread(source.data, 1, (size_t)length, file);
    fclose(file);
    source.data[source.length] = '\0';
    end = source.data + source.length;
    p = source.data;

    while (p < end) {
        const char *marker = strstr(p, "/*DSCONV_MULTI_RETURN:");
        const char *tag_start, *separator, *tag_end, *comment_end, *body, *body_end;
        char tag[320], *count_end;
        unsigned long expected;
        Text body_output = {0};
        if (!marker || marker >= end) {
            append_n(&output, p, (size_t)(end - p));
            break;
        }
        append_n(&output, p, (size_t)(marker - p));
        tag_start = marker + strlen("/*DSCONV_MULTI_RETURN:");
        separator = strchr(tag_start, ':');
        comment_end = strstr(tag_start, "*/");
        if (!separator || !comment_end || separator >= comment_end ||
            (size_t)(separator - tag_start) >= sizeof(tag)) {
            fprintf(stderr, "%s: malformed backend marker\n", path);
            free(source.data);
            free(output.data);
            return 0;
        }
        tag_end = separator;
        memcpy(tag, tag_start, (size_t)(tag_end - tag_start));
        tag[tag_end - tag_start] = '\0';
        expected = strtoul(separator + 1, &count_end, 10);
        if (count_end == separator + 1 || count_end != comment_end) {
            fprintf(stderr, "%s: malformed backend marker count\n", path);
            free(source.data);
            free(output.data);
            return 0;
        }
        body = comment_end + 2;
        while (body < end && isspace((unsigned char)*body)) ++body;
        if (body >= end || *body != '{' ||
            !(body_end = skip_group(body, end, '{', '}'))) {
            fprintf(stderr, "%s: missing function body after backend marker\n", path);
            free(source.data);
            free(output.data);
            return 0;
        }
        if (!transform_body(body + 1, body_end - 1, tag, (size_t)expected,
                            &body_output, path)) {
            free(body_output.data);
            free(source.data);
            free(output.data);
            return 0;
        }
        append_n(&output, body, 1);
        append(&output, body_output.data ? body_output.data : "");
        append_n(&output, body_end - 1, 1);
        p = body_end;
        free(body_output.data);
        changed = 1;
    }
    free(source.data);
    if (changed) {
        file = fopen(path, "wb");
        if (!file || fwrite(output.data, 1, output.length, file) != output.length) {
            if (file) fclose(file);
            fprintf(stderr, "Cannot write %s\n", path);
            free(output.data);
            return 0;
        }
        fclose(file);
    }
    free(output.data);
    return 1;
}

int
main(int argc,
     char **argv)
{
    int i, ok = 1;
    if (argc < 2) {
        fprintf(stderr, "Usage: preprocessor.exe processed\\source.c [...]\n");
        return EXIT_FAILURE;
    }
    for (i = 1; i < argc; ++i) {
        if (!process_file(argv[i])) ok = 0;
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
