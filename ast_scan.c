#include "dsconv2_internal.h"

static const char *skip_whitespace(const char *text, const char *end)
{
    while (text < end && isspace((unsigned char)*text)) {
        ++text;
    }
    return text;
}

static const char *find_property(const char *object, const char *end,
                                 const char *name)
{
    char key[64];
    size_t name_length = strlen(name);
    const char *found;

    if (name_length + 3 > sizeof(key)) {
        return NULL;
    }
    sprintf(key, "\"%s\"", name);
    found = object;
    while ((found = strstr(found, key)) != NULL && found < end) {
        const char *value = found + strlen(key);
        value = skip_whitespace(value, end);
        if (value < end && *value == ':') {
            return skip_whitespace(value + 1, end);
        }
        ++found;
    }
    return NULL;
}

static const char *json_object_end(const char *object, const char *limit)
{
    const char *cursor;
    size_t depth = 0;
    int in_string = 0;
    int escaped = 0;

    if (object >= limit || *object != '{') {
        return NULL;
    }
    for (cursor = object; cursor < limit; ++cursor) {
        if (in_string) {
            if (escaped) {
                escaped = 0;
            } else if (*cursor == '\\') {
                escaped = 1;
            } else if (*cursor == '"') {
                in_string = 0;
            }
        } else if (*cursor == '"') {
            in_string = 1;
        } else if (*cursor == '{') {
            ++depth;
        } else if (*cursor == '}' && --depth == 0) {
            return cursor + 1;
        }
    }
    return NULL;
}

static const char *json_string_end(const char *value, const char *limit)
{
    const char *cursor;
    int escaped = 0;

    if (value >= limit || *value != '"') {
        return NULL;
    }
    for (cursor = value + 1; cursor < limit; ++cursor) {
        if (escaped) {
            escaped = 0;
        } else if (*cursor == '\\') {
            escaped = 1;
        } else if (*cursor == '"') {
            return cursor + 1;
        }
    }
    return NULL;
}

static const char *json_value_end(const char *value, const char *limit)
{
    const char *cursor;
    size_t depth = 0;
    int in_string = 0;
    int escaped = 0;
    char initial_close;

    if (value >= limit) {
        return NULL;
    }
    if (*value == '"') {
        return json_string_end(value, limit);
    }
    if (*value == '{' || *value == '[') {
        initial_close = *value == '{' ? '}' : ']';
        for (cursor = value; cursor < limit; ++cursor) {
            if (in_string) {
                if (escaped) {
                    escaped = 0;
                } else if (*cursor == '\\') {
                    escaped = 1;
                } else if (*cursor == '"') {
                    in_string = 0;
                }
            } else if (*cursor == '"') {
                in_string = 1;
            } else if (*cursor == '{' || *cursor == '[') {
                ++depth;
            } else if (*cursor == '}' || *cursor == ']') {
                if (--depth == 0) {
                    return *cursor == initial_close ? cursor + 1 : NULL;
                }
            }
        }
        return NULL;
    }
    cursor = value;
    while (cursor < limit && *cursor != ',' && *cursor != '}' &&
           *cursor != ']') {
        ++cursor;
    }
    return cursor;
}

static const char *find_direct_property(const char *object, const char *end,
                                        const char *name)
{
    const char *cursor;
    size_t name_length = strlen(name);

    if (object >= end || *object != '{') {
        return NULL;
    }
    cursor = object + 1;
    while (cursor < end) {
        const char *key_end;
        const char *value;
        cursor = skip_whitespace(cursor, end);
        if (cursor >= end || *cursor == '}') {
            break;
        }
        key_end = json_string_end(cursor, end);
        if (key_end == NULL) {
            return NULL;
        }
        value = skip_whitespace(key_end, end);
        if (value >= end || *value != ':') {
            return NULL;
        }
        value = skip_whitespace(value + 1, end);
        if ((size_t)(key_end - cursor - 2) == name_length &&
            memcmp(cursor + 1, name, name_length) == 0) {
            return value;
        }
        cursor = json_value_end(value, end);
        if (cursor == NULL) {
            return NULL;
        }
        cursor = skip_whitespace(cursor, end);
        if (cursor < end && *cursor == ',') {
            ++cursor;
        }
    }
    return NULL;
}

static char *json_string_value(const char *value, const char *end)
{
    char *result;
    char *output;
    const char *cursor;

    if (value >= end || *value != '"') {
        return NULL;
    }
    result = (char *)malloc((size_t)(end - value) + 1);
    if (result == NULL) {
        return NULL;
    }
    output = result;
    for (cursor = value + 1; cursor < end && *cursor != '"'; ++cursor) {
        if (*cursor == '\\' && cursor + 1 < end) {
            ++cursor;
            switch (*cursor) {
            case '"':
            case '\\':
            case '/':
                *output++ = *cursor;
                break;
            case 'n':
                *output++ = '\n';
                break;
            case 'r':
                *output++ = '\r';
                break;
            case 't':
                *output++ = '\t';
                break;
            case 'u':
                *output++ = '?';
                if (cursor + 4 < end) {
                    cursor += 4;
                }
                break;
            default:
                *output++ = *cursor;
                break;
            }
        } else {
            *output++ = *cursor;
        }
    }
    *output = '\0';
    return result;
}

static char *json_member_string(const char *object, const char *end,
                                const char *name)
{
    const char *value = find_direct_property(object, end, name);
    return value == NULL ? NULL : json_string_value(value, end);
}

SourceFile *source_files_get(SourceFiles *files, const char *path)
{
    char resolved[MAX_PATH];
    SourceFile *items;
    size_t index;
    size_t capacity;

    if (path == NULL || path[0] == '<' || !resolve_path(path, resolved)) {
        return NULL;
    }
    for (index = 0; index < files->count; ++index) {
        if (_stricmp(files->items[index].path, resolved) == 0) {
            return &files->items[index];
        }
    }
    if (files->count == files->capacity) {
        capacity = files->capacity == 0 ? 8 : files->capacity * 2;
        items = (SourceFile *)realloc(files->items,
                                      capacity * sizeof(*items));
        if (items == NULL) {
            fprintf(stderr, "Out of memory while loading source files.\n");
            return NULL;
        }
        files->items = items;
        files->capacity = capacity;
    }
    files->items[files->count].path =
        copy_string_range(resolved, strlen(resolved));
    files->items[files->count].contents.data = NULL;
    files->items[files->count].contents.length = 0;
    if (files->items[files->count].path == NULL ||
        !read_file(resolved, &files->items[files->count].contents)) {
        free(files->items[files->count].path);
        files->items[files->count].path = NULL;
        return NULL;
    }
    return &files->items[files->count++];
}

int source_line_column(const Buffer *source, size_t offset,
                              size_t *line, size_t *column)
{
    size_t index;

    if (offset > source->length) {
        return 0;
    }
    *line = 1;
    *column = 1;
    for (index = 0; index < offset; ++index) {
        if (source->data[index] == '\n') {
            ++*line;
            *column = 1;
        } else {
            ++*column;
        }
    }
    return 1;
}

int result_add(Results *results, const char *file, const char *kind,
                      const char *name, const char *parent, size_t start,
                      size_t finish, size_t line, size_t column,
                      const char *snippet, size_t snippet_length,
                      int primary, int nested, int typedef_decl,
                      int commented)
{
    Result *items;
    Result *result;
    size_t capacity;
    size_t tag_size;
    size_t index;
    const char *result_name = name != NULL && name[0] != '\0'
                                  ? name
                                  : "<anonymous>";
    const char *result_parent = parent != NULL ? parent : "";
    char *tag;

    tag_size = strlen(file) + strlen(kind) + strlen(result_name) +
               strlen(result_parent) + 128;
    tag = (char *)malloc(tag_size);
    if (tag == NULL) {
        return 0;
    }
    snprintf(tag, tag_size, "%s|%zu:%zu|%zu-%zu|%s|%s|%s", file, line, column,
             start, finish, kind, result_name, result_parent);
    for (index = 0; index < results->count; ++index) {
        if (strcmp(results->items[index].tag, tag) == 0) {
            free(tag);
            return 1;
        }
    }

    if (results->count == results->capacity) {
        capacity = results->capacity == 0 ? 16 : results->capacity * 2;
        items = (Result *)realloc(results->items,
                                  capacity * sizeof(*items));
        if (items == NULL) {
            free(tag);
            return 0;
        }
        results->items = items;
        results->capacity = capacity;
    }
    result = &results->items[results->count];
    memset(result, 0, sizeof(*result));
    result->file = copy_string_range(file, strlen(file));
    result->kind = copy_string_range(kind, strlen(kind));
    result->name = copy_string_range(result_name, strlen(result_name));
    result->parent = copy_string_range(result_parent, strlen(result_parent));
    result->tag = tag;
    result->snippet = copy_string_range(snippet, snippet_length);
    result->start = start;
    result->finish = finish;
    result->tag_number = results->count + 1;
    result->line = line;
    result->column = column;
    result->primary = primary;
    result->nested = nested;
    result->typedef_decl = typedef_decl;
    result->commented = commented;
    if (result->file == NULL || result->kind == NULL || result->name == NULL ||
        result->parent == NULL || result->snippet == NULL) {
        free(result->file);
        free(result->kind);
        free(result->name);
        free(result->parent);
        free(result->tag);
        free(result->snippet);
        memset(result, 0, sizeof(*result));
        return 0;
    }
    ++results->count;
    return 1;
}

void string_list_free(StringList *list)
{
    size_t index;
    for (index = 0; index < list->count; ++index) {
        free(list->items[index]);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static int json_number(const char *object, const char *end, const char *name,
                       size_t *number)
{
    const char *value = find_property(object, end, name);
    char *parsed_end;
    unsigned long parsed;

    if (value == NULL || value >= end || !isdigit((unsigned char)*value)) {
        return 0;
    }
    parsed = strtoul(value, &parsed_end, 10);
    if (parsed_end > end || parsed > (unsigned long)SIZE_MAX) {
        return 0;
    }
    *number = (size_t)parsed;
    return 1;
}

static int get_source_range(const char *object, const char *end,
                            size_t *start, size_t *finish)
{
    const char *inner = find_property(object, end, "inner");
    const char *header_end = inner != NULL ? inner : end;
    const char *range = find_property(object, header_end, "range");
    const char *range_end;
    const char *begin;
    const char *begin_end;
    const char *last;
    const char *last_end;
    size_t end_offset;
    size_t token_length;

    if (range == NULL || range >= header_end || *range != '{') {
        return 0;
    }
    range_end = json_object_end(range, header_end);
    if (range_end == NULL) {
        return 0;
    }
    begin = find_property(range, range_end, "begin");
    last = find_property(range, range_end, "end");
    if (begin == NULL || last == NULL || *begin != '{' || *last != '{') {
        return 0;
    }
    begin_end = json_object_end(begin, range_end);
    last_end = json_object_end(last, range_end);
    if (begin_end == NULL || last_end == NULL ||
        !json_number(begin, begin_end, "offset", start) ||
        !json_number(last, last_end, "offset", &end_offset) ||
        !json_number(last, last_end, "tokLen", &token_length) ||
        end_offset > SIZE_MAX - token_length) {
        return 0;
    }
    *finish = end_offset + token_length;
    return *finish >= *start;
}

static size_t include_trailing_semicolon(const char *source, size_t source_size,
                                         size_t finish)
{
    size_t cursor = finish;

    while (cursor < source_size &&
           (source[cursor] == ' ' || source[cursor] == '\t' ||
            source[cursor] == '\r' || source[cursor] == '\n')) {
        ++cursor;
    }
    return cursor < source_size && source[cursor] == ';' ? cursor + 1 : finish;
}

static int expected_diagnostic_offset(const char *line, const char *line_end,
                                      const char *input_path,
                                      size_t *source_line,
                                      size_t *source_column)
{
    const char *marker = strstr(line, ": error: expected ");
    const char *position;
    const char *path_end;
    const char *line_digits;
    const char *column_digits;
    unsigned long parsed_line;
    unsigned long parsed_column;
    char *parsed_end;
    size_t input_path_length = strlen(input_path);

    if (marker == NULL || marker >= line_end) {
        marker = strstr(line, ": warning: expected ");
    }
    if (marker == NULL || marker >= line_end) {
        return 0;
    }

    position = marker;
    column_digits = position;
    while (column_digits > line && isdigit((unsigned char)column_digits[-1])) {
        --column_digits;
    }
    if (column_digits == position || column_digits == line ||
        column_digits[-1] != ':') {
        return 0;
    }
    parsed_column = strtoul(column_digits, &parsed_end, 10);
    if (parsed_end != position) {
        return 0;
    }

    position = column_digits - 1;
    line_digits = position;
    while (line_digits > line && isdigit((unsigned char)line_digits[-1])) {
        --line_digits;
    }
    if (line_digits == position || line_digits == line ||
        line_digits[-1] != ':') {
        return 0;
    }
    parsed_line = strtoul(line_digits, &parsed_end, 10);
    if (parsed_end != position) {
        return 0;
    }

    path_end = line_digits - 1;
    if ((size_t)(path_end - line) != input_path_length ||
        _strnicmp(line, input_path, input_path_length) != 0 ||
        parsed_line == 0 || parsed_column == 0 ||
        parsed_line > SIZE_MAX || parsed_column > SIZE_MAX) {
        return 0;
    }
    *source_line = (size_t)parsed_line;
    *source_column = (size_t)parsed_column;
    return 1;
}

static int source_position(const Buffer *source, size_t line,
                           size_t column, size_t *offset)
{
    size_t current_line = 1;
    size_t current_offset = 0;

    while (current_line < line && current_offset < source->length) {
        if (source->data[current_offset++] == '\n') {
            ++current_line;
        }
    }
    if (current_line != line || column - 1 > source->length - current_offset) {
        return 0;
    }
    *offset = current_offset + column - 1;
    return 1;
}

static int has_syntax_error_in_range(const Buffer *diagnostics,
                                     const Buffer *source,
                                     const char *input_path, size_t start,
                                     size_t finish)
{
    const char *line = diagnostics->data;
    const char *limit = diagnostics->data + diagnostics->length;

    while (line < limit) {
        const char *line_end = memchr(line, '\n', (size_t)(limit - line));
        size_t diagnostic_line;
        size_t diagnostic_column;
        size_t offset;

        if (line_end == NULL) {
            line_end = limit;
        }
        if (expected_diagnostic_offset(line, line_end, input_path,
                                       &diagnostic_line,
                                       &diagnostic_column) &&
            source_position(source, diagnostic_line, diagnostic_column,
                            &offset) &&
            offset >= start && offset <= finish) {
            return 1;
        }
        line = line_end + (line_end < limit);
    }
    return 0;
}

static int string_list_contains_exact(const StringList *list,
                                      const char *value)
{
    size_t index;
    for (index = 0; index < list->count; ++index) {
        if (strcmp(list->items[index], value) == 0) {
            return 1;
        }
    }
    return 0;
}

static int is_source_path(const Options *options, const char *path)
{
    return string_list_contains(&options->sources, path);
}

static int should_scan_file(const Options *options, const char *path)
{
    if (is_source_path(options, path)) {
        return !string_list_contains(&options->skip_sources, path);
    }
    if (string_list_contains(&options->skip_headers, path)) {
        return 0;
    }
    return options->all_includes ||
           string_list_contains(&options->scan_headers, path);
}

static int is_type_keyword(const char *token)
{
    static const char *keywords[] = {
        "auto",     "char",    "const",    "double",  "enum",
        "extern",   "float",   "inline",   "int",     "long",
        "register", "restrict","short",    "signed",  "sizeof",
        "static",   "struct",  "typedef",  "union",   "unsigned",
        "void",     "volatile","_Atomic",  "_Bool",   "_Complex",
        "_Imaginary"
    };
    size_t index;
    for (index = 0; index < sizeof(keywords) / sizeof(keywords[0]); ++index) {
        if (strcmp(token, keywords[index]) == 0) {
            return 1;
        }
    }
    return 0;
}

static int collect_type_identifiers(const char *type, StringList *names)
{
    const char *cursor = type;
    while (*cursor != '\0') {
        if (isalpha((unsigned char)*cursor) || *cursor == '_') {
            const char *start = cursor++;
            char *identifier;
            while (isalnum((unsigned char)*cursor) || *cursor == '_') {
                ++cursor;
            }
            identifier = copy_string_range(start, (size_t)(cursor - start));
            if (identifier == NULL) {
                return 0;
            }
            if (!is_type_keyword(identifier) &&
                !string_list_contains_exact(names, identifier) &&
                !string_list_add(names, identifier)) {
                free(identifier);
                return 0;
            }
            free(identifier);
        } else {
            ++cursor;
        }
    }
    return 1;
}

Result *find_parent_result(Results *results, const char *file,
                                  size_t start, size_t finish)
{
    Result *parent = NULL;
    size_t index;
    size_t smallest_span = SIZE_MAX;

    for (index = 0; index < results->count; ++index) {
        Result *candidate = &results->items[index];
        size_t span;
        if ((strcmp(candidate->kind, "struct") != 0 &&
             strcmp(candidate->kind, "union") != 0) ||
            _stricmp(candidate->file, file) != 0 ||
            candidate->start > start || candidate->finish < finish ||
             candidate->start == start) {
            continue;
        }
        span = candidate->finish - candidate->start;
        if (span < smallest_span) {
            parent = candidate;
            smallest_span = span;
        }
    }
    return parent;
}

char *build_parent_path(const Result *parent)
{
    size_t length;
    char *path;

    if (parent == NULL) {
        return copy_string_range("", 0);
    }
    length = strlen(parent->parent) + strlen(parent->name) + 2;
    path = (char *)malloc(length);
    if (path == NULL) {
        return NULL;
    }
    if (parent->parent[0] == '\0') {
        snprintf(path, length, "%s", parent->name);
    } else {
        snprintf(path, length, "%s.%s", parent->parent, parent->name);
    }
    return path;
}

static char *read_node_type(const char *object, const char *object_end)
{
    const char *header_end = find_direct_property(object, object_end, "inner");
    const char *type = find_direct_property(
        object, header_end != NULL ? header_end : object_end, "type");
    const char *type_end;

    if (type == NULL || *type != '{') {
        return NULL;
    }
    type_end = json_object_end(type, object_end);
    if (type_end == NULL) {
        return NULL;
    }
    return json_member_string(type, type_end, "qualType");
}

static int find_complete_aggregate_kind(const char *object, const char *end,
                                       char *result_kind,
                                       size_t result_kind_size)
{
    const char *search = object;

    while (search < end) {
        const char record_marker[] = "\"kind\": \"RecordDecl\"";
        const char enum_marker[] = "\"kind\": \"EnumDecl\"";
        const char *record = strstr(search, record_marker);
        const char *enumeration = strstr(search, enum_marker);
        const char *marker;
        const char *node;
        const char *node_end;
        const char *header_end;
        char *tag;
        size_t marker_length;

        if (record == NULL || record >= end) {
            record = NULL;
        }
        if (enumeration == NULL || enumeration >= end) {
            enumeration = NULL;
        }
        if (record == NULL && enumeration == NULL) {
            return 0;
        }
        marker = record == NULL ? enumeration
                                : enumeration == NULL || record < enumeration
                                      ? record
                                      : enumeration;
        marker_length =
            marker == record ? sizeof(record_marker) - 1
                             : sizeof(enum_marker) - 1;
        node = marker;
        while (node > object && *node != '{') {
            --node;
        }
        node_end = json_object_end(node, end);
        if (node_end == NULL) {
            return 0;
        }
        header_end = find_direct_property(node, node_end, "inner");
        if (header_end == NULL) {
            header_end = node_end;
        }
        if (marker == record) {
            const char *complete =
                find_direct_property(node, header_end, "completeDefinition");
            tag = json_member_string(node, header_end, "tagUsed");
            if (complete != NULL && strncmp(complete, "true", 4) == 0 &&
                tag != NULL &&
                (strcmp(tag, "struct") == 0 || strcmp(tag, "union") == 0)) {
                snprintf(result_kind, result_kind_size, "%s", tag);
                free(tag);
                return 1;
            }
            free(tag);
        } else {
            const char *inner = find_direct_property(node, node_end, "inner");
            const char *constant =
                inner != NULL
                    ? strstr(inner, "\"kind\": \"EnumConstantDecl\"")
                    : NULL;
            if (constant != NULL && constant < node_end) {
                snprintf(result_kind, result_kind_size, "enum");
                return 1;
            }
        }
        search = marker + marker_length;
    }
    return 0;
}

static int node_is_data_structure(const char *kind, const char *object,
                                 const char *object_end,
                                 const Buffer *source, size_t start,
                                 size_t finish, const char *name,
                                 char *result_kind, size_t result_kind_size,
                                 char **type_out)
{
    const char *header_end =
        find_direct_property(object, object_end, "inner");
    const char *properties_end =
        header_end != NULL ? header_end : object_end;
    char *tag;
    char *type;
    const char *inner;
    int has_initializer_list;
    int is_array;
    int has_pointer;
    int direct_array;

    if (strcmp(kind, "RecordDecl") == 0) {
        const char *complete =
            find_direct_property(object, properties_end, "completeDefinition");
        tag = json_member_string(object, properties_end, "tagUsed");
        if (complete != NULL && strncmp(complete, "true", 4) == 0 &&
            tag != NULL &&
            (strcmp(tag, "struct") == 0 || strcmp(tag, "union") == 0)) {
            snprintf(result_kind, result_kind_size, "%s", tag);
            free(tag);
            return 1;
        }
        free(tag);
        return 0;
    }
    if (strcmp(kind, "EnumDecl") == 0) {
        inner = find_direct_property(object, object_end, "inner");
        if (inner != NULL) {
            const char *constant = strstr(inner, "\"kind\": \"EnumConstantDecl\"");
            if (constant != NULL && constant < object_end) {
                snprintf(result_kind, result_kind_size, "enum");
                return 1;
            }
        }
        return 0;
    }
    if (strcmp(kind, "VarDecl") != 0 &&
        strcmp(kind, "FieldDecl") != 0 &&
        strcmp(kind, "TypedefDecl") != 0) {
        return 0;
    }

    type = read_node_type(object, object_end);
    if (type == NULL) {
        return 0;
    }
    is_array = strchr(type, '[') != NULL;
    has_pointer = strchr(type, '*') != NULL;
    direct_array =
        has_array_declarator(source, start, finish, name);
    if (strcmp(kind, "TypedefDecl") == 0 && !is_array &&
        find_complete_aggregate_kind(object, object_end, result_kind,
                                     result_kind_size)) {
        *type_out = type;
        return 1;
    }
    if (!is_array) {
        free(type);
        return 0;
    }
    inner = find_direct_property(object, object_end, "inner");
    has_initializer_list = 0;
    if (inner != NULL) {
        const char *initializer = strstr(inner, "\"kind\": \"InitListExpr\"");
        has_initializer_list = initializer != NULL && initializer < object_end;
    }
    if (has_pointer && !direct_array && !has_initializer_list) {
        free(type);
        return 0;
    }
    snprintf(result_kind, result_kind_size, "%s",
             has_pointer ? "pointer-array" : "array");
    *type_out = type;
    return 1;
}

int scan_ast(const Buffer *ast, const Buffer *diagnostics,
                    const char *unit_path, const char *primary_path,
                    const Options *options, SourceFiles *source_files,
                    Results *results, StringList *reachable_types)
{
    const char *search = ast->data;
    const char *limit = ast->data + ast->length;
    char current_file[MAX_PATH];

    if (strlen(unit_path) >= sizeof(current_file)) {
        return 0;
    }
    strcpy(current_file, unit_path);

    while (search < limit) {
        const char marker[] = "\"kind\": \"";
        const char *kind_value = strstr(search, marker);
        const char *object;
        const char *object_end;
        const char *header_end;
        const char *location;
        const char *location_end;
        char *explicit_file = NULL;
        char *kind = NULL;
        char *type = NULL;
        char *name = NULL;
        char result_kind[32];
        size_t start;
        size_t finish;
        size_t line;
        size_t column;
        SourceFile *source_file;
        Result *parent;
        char *parent_path = NULL;
        int is_primary;
        int nested;
        int candidate = 0;

        if (kind_value == NULL || kind_value >= limit) {
            break;
        }
        object = kind_value;
        while (object > ast->data && *object != '{') {
            --object;
        }
        object_end = json_object_end(object, limit);
        search = kind_value + sizeof(marker) - 1;
        if (object_end == NULL) {
            continue;
        }
        header_end = find_direct_property(object, object_end, "inner");
        if (header_end == NULL) {
            header_end = object_end;
        }
        kind = json_member_string(object, header_end, "kind");
        if (kind == NULL) {
            continue;
        }
        location = find_direct_property(object, header_end, "loc");
        if (location != NULL && *location == '{') {
            location_end = json_object_end(location, object_end);
            if (location_end != NULL) {
                explicit_file =
                    json_member_string(location, location_end, "file");
            }
        }
        if (explicit_file != NULL && explicit_file[0] != '\0' &&
            explicit_file[0] != '<') {
            char resolved[MAX_PATH];
            if (resolve_path(explicit_file, resolved)) {
                strcpy(current_file, resolved);
            } else if (strlen(explicit_file) < sizeof(current_file)) {
                strcpy(current_file, explicit_file);
            }
        }
        free(explicit_file);

        if (!should_scan_file(options, current_file) ||
            !get_source_range(object, object_end, &start, &finish)) {
            free(kind);
            continue;
        }
        source_file = source_files_get(source_files, current_file);
        if (source_file == NULL) {
            free(kind);
            continue;
        }
        if (start >= source_file->contents.length ||
            finish > source_file->contents.length) {
            free(kind);
            continue;
        }

        name = json_member_string(object, header_end, "name");
        memset(result_kind, 0, sizeof(result_kind));
        candidate = node_is_data_structure(
            kind, object, object_end, &source_file->contents, start, finish,
            name, result_kind, sizeof(result_kind), &type);
        if (candidate &&
            (strcmp(kind, "RecordDecl") == 0 ||
             strcmp(kind, "EnumDecl") == 0)) {
            parent = find_parent_result(results, current_file, start, finish);
            if (parent != NULL && parent->typedef_decl) {
                candidate = 0;
            }
        }
        if (candidate &&
            has_syntax_error_in_range(diagnostics, &source_file->contents,
                                      current_file, start, finish)) {
            candidate = 0;
        }
        if (!candidate) {
            if (strcmp(kind, "FieldDecl") == 0 &&
                _stricmp(current_file, primary_path) == 0) {
                parent = find_parent_result(results, current_file, start,
                                            finish);
                if (parent != NULL && (options->scan_nested || !parent->nested)) {
                    type = read_node_type(object, object_end);
                    if (type != NULL &&
                        !collect_type_identifiers(type, reachable_types)) {
                        free(type);
                        free(kind);
                        return 0;
                    }
                }
            }
            free(name);
            free(type);
            free(kind);
            continue;
        }

        parent = find_parent_result(results, current_file, start, finish);
        nested = parent != NULL;
        parent_path = build_parent_path(parent);
        if (parent_path == NULL ||
            !source_line_column(&source_file->contents, start, &line,
                                &column)) {
            free(name);
            free(type);
            free(kind);
            free(parent_path);
            return 0;
        }
        finish = include_trailing_semicolon(source_file->contents.data,
                                            source_file->contents.length,
                                            finish);
        is_primary = _stricmp(current_file, primary_path) == 0;
        if (!result_add(results, current_file, result_kind,
                        name != NULL ? name : "", parent_path, start, finish,
                        line, column, source_file->contents.data + start,
                        finish - start, is_primary, nested,
                        strcmp(kind, "TypedefDecl") == 0, 0)) {
            free(name);
            free(type);
            free(kind);
            free(parent_path);
            return 0;
        }
        if (is_primary && type != NULL) {
            int collect_reference = 1;
            if (strcmp(kind, "FieldDecl") == 0) {
                Result *field_parent =
                    find_parent_result(results, current_file, start, finish);
                collect_reference =
                    field_parent != NULL &&
                    (options->scan_nested || !field_parent->nested);
            }
            if (collect_reference &&
                !collect_type_identifiers(type, reachable_types)) {
                free(name);
                free(type);
                free(kind);
                free(parent_path);
                return 0;
            }
        }
        free(name);
        free(type);
        free(kind);
        free(parent_path);
    }
    return 1;
}

static int tag_selector_matches(const Result *result, const char *selector)
{
    const char *digits = selector;
    size_t digit_count = strlen(selector);
    size_t number = 0;
    size_t index;

    if (strcmp(selector, result->tag) == 0) {
        return 1;
    }
    if (digit_count >= 3 && selector[0] == '[' && selector[1] == '#' &&
        selector[digit_count - 1] == ']') {
        digits = selector + 2;
        digit_count -= 3;
    } else if (digit_count >= 2 && selector[0] == '#') {
        digits = selector + 1;
        --digit_count;
    } else if (digit_count >= 3 && selector[0] == '[' &&
               selector[digit_count - 1] == ']') {
        digits = selector + 1;
        digit_count -= 2;
    }
    if (digit_count == 0) {
        return 0;
    }
    for (index = 0; index < digit_count; ++index) {
        size_t digit;
        if (!isdigit((unsigned char)digits[index])) {
            return 0;
        }
        digit = (size_t)(digits[index] - '0');
        if (number > (SIZE_MAX - digit) / 10) {
            return 0;
        }
        number = number * 10 + digit;
    }
    return number == result->tag_number;
}

static int result_is_selected(const Result *result, const Options *options,
                              const StringList *reachable_types)
{
    size_t index;
    int explicit_source = is_source_path(options, result->file);

    if (result->nested && !options->scan_nested) {
        return 0;
    }
    if (!result->primary && explicit_source && !options->all_sources &&
        !string_list_contains_exact(reachable_types, result->name)) {
        return 0;
    }
    if (options->include_tags.count > 0) {
        int included = 0;
        for (index = 0; index < options->include_tags.count; ++index) {
            if (tag_selector_matches(result, options->include_tags.items[index])) {
                included = 1;
                break;
            }
        }
        if (!included) {
            return 0;
        }
    }
    for (index = 0; index < options->exclude_tags.count; ++index) {
        if (tag_selector_matches(result, options->exclude_tags.items[index])) {
            return 0;
        }
    }
    return 1;
}

void print_results(const Results *results, const Options *options,
                   const StringList *reachable_types)
{
    size_t index;
    size_t count = 0;

    for (index = 0; index < results->count; ++index) {
        const Result *result = &results->items[index];
        if (!result_is_selected(result, options, reachable_types)) {
            continue;
        }
        if (count > 0) {
            putchar('\n');
        }
        printf("[#%zu] %s%s\n", result->tag_number, result->tag,
               result->commented ? " (comment)" : "");
        if (result->commented) {
            puts("/*\n...");
        }
        fwrite(result->snippet, 1, strlen(result->snippet), stdout);
        putchar('\n');
        if (result->commented) {
            puts("...\n*/");
        }
        ++count;
    }
    if (count == 0) {
        puts("no data structure information found");
    }
}

