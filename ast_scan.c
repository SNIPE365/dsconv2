#include "dsconv2_internal.h"

typedef struct {
    size_t start, end;
} JsonObjectSpan;

typedef struct {
    JsonObjectSpan *spans;
    size_t count, capacity;
} JsonObjectIndex;

typedef struct {
    size_t *items;
    size_t count, capacity;
} JsonOffsetStack;

static const char *skip_whitespace(const char *text, const char *end)
{
    while (text < end && isspace((unsigned char)*text)) {
        ++text;
    }
    return text;
}

/* First "name": occurrence anywhere inside [object, end); returns its value. */
static const char *find_property(const char *object, const char *end, const char *name)
{
    char key[64];
    const char *found = object, *value;

    sprintf(key, "\"%s\"", name);
    while ((found = strstr(found, key)) != NULL && found < end) {
        value = skip_whitespace(found + strlen(key), end);
        if (value < end && *value == ':') {
            return skip_whitespace(value + 1, end);
        }
        ++found;
    }
    return NULL;
}

/* End of the JSON value (string, object, array or scalar) starting at value. */
static const char *json_value_end(const char *value, const char *limit)
{
    const char *cursor = value;
    int depth = 0, in_string = 0;

    if (value >= limit) {
        return NULL;
    }
    if (*value != '"' && *value != '{' && *value != '[') {
        while (cursor < limit && *cursor != ',' && *cursor != '}' && *cursor != ']') {
            ++cursor;
        }
        return cursor;
    }
    for (; cursor < limit; ++cursor) {
        if (in_string && *cursor == '\\') {
            ++cursor;
        } else if (*cursor == '"') {
            in_string = !in_string;
            if (!in_string && depth == 0) {
                return cursor + 1;
            }
        } else if (!in_string && (*cursor == '{' || *cursor == '[')) {
            ++depth;
        } else if (!in_string && (*cursor == '}' || *cursor == ']') && --depth == 0) {
            return cursor + 1;
        }
    }
    return NULL;
}

static const char *json_object_end(const char *object, const char *limit)
{
    return object != NULL && object < limit && *object == '{'
               ? json_value_end(object, limit)
               : NULL;
}

static void index_json_objects(const Buffer *json, JsonObjectIndex *index)
{
    JsonOffsetStack open = {0};
    size_t position;
    int in_string = 0, escaped = 0;

    for (position = 0; position < json->length; ++position) {
        char character = json->data[position];

        if (in_string) {
            if (escaped) {
                escaped = 0;
            } else if (character == '\\') {
                escaped = 1;
            } else if (character == '"') {
                in_string = 0;
            }
        } else if (character == '"') {
            in_string = 1;
        } else if (character == '{') {
            size_t span_index;
            if (index->count == index->capacity) {
                index->capacity = index->capacity ? index->capacity * 2 : 256;
                index->spans = (JsonObjectSpan *)xrealloc(
                    index->spans, index->capacity * sizeof(*index->spans));
            }
            span_index = index->count++;
            index->spans[span_index].start = position;
            index->spans[span_index].end = 0;
            if (open.count == open.capacity) {
                open.capacity = open.capacity ? open.capacity * 2 : 32;
                open.items = (size_t *)xrealloc(
                    open.items, open.capacity * sizeof(*open.items));
            }
            open.items[open.count++] = span_index;
        } else if (character == '}' && open.count > 0) {
            index->spans[open.items[--open.count]].end = position + 1;
        }
    }

    free(open.items);
}

static const char *indexed_json_object_end(const JsonObjectIndex *index,
                                           const char *object,
                                           const char *limit,
                                           const char *json_start)
{
    size_t offset, low = 0, high = index->count;

    if (object == NULL || object < json_start || object >= limit || *object != '{') {
        return NULL;
    }
    offset = (size_t)(object - json_start);

    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (index->spans[middle].start < offset) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (low < index->count && index->spans[low].start == offset &&
        index->spans[low].end > offset &&
        json_start + index->spans[low].end <= limit) {
        return json_start + index->spans[low].end;
    }
    return json_object_end(object, limit);
}

/* Value of a member of this object itself (not of nested objects). */
static const char *find_direct_property(const char *object, const char *end,
                                        const char *name)
{
    const char *cursor = object + 1, *key_end, *value;
    size_t length = strlen(name);

    if (object >= end || *object != '{') {
        return NULL;
    }
    while ((cursor = skip_whitespace(cursor, end)) < end && *cursor != '}') {
        key_end = *cursor == '"' ? json_value_end(cursor, end) : NULL;
        if (key_end == NULL) {
            return NULL;
        }
        value = skip_whitespace(key_end, end);
        if (value >= end || *value != ':') {
            return NULL;
        }
        value = skip_whitespace(value + 1, end);
        if ((size_t)(key_end - cursor - 2) == length &&
            memcmp(cursor + 1, name, length) == 0) {
            return value;
        }
        if ((cursor = json_value_end(value, end)) == NULL) {
            return NULL;
        }
        cursor = skip_whitespace(cursor, end);
        if (cursor < end && *cursor == ',') {
            ++cursor;
        }
    }
    return NULL;
}

static char *json_member_string(const char *object, const char *end, const char *name)
{
    const char *value = find_direct_property(object, end, name), *cursor;
    char *result, *output;

    if (value == NULL || value >= end || *value != '"') {
        return NULL;
    }
    result = output = (char *)xrealloc(NULL, (size_t)(end - value) + 1);
    for (cursor = value + 1; cursor < end && *cursor != '"'; ++cursor) {
        if (*cursor == '\\' && cursor + 1 < end) {
            ++cursor;
            *output++ = *cursor == 'n' ? '\n' : *cursor == 'r' ? '\r'
                      : *cursor == 't' ? '\t' : *cursor == 'u' ? '?' : *cursor;
            if (*cursor == 'u' && cursor + 4 < end) {
                cursor += 4;
            }
        } else {
            *output++ = *cursor;
        }
    }
    *output = '\0';
    return result;
}

static int json_number(const char *object, const char *end, const char *name,
                       size_t *number)
{
    const char *value = end != NULL ? find_property(object, end, name) : NULL;
    char *parsed_end;
    unsigned long parsed;

    if (value == NULL || value >= end || !isdigit((unsigned char)*value)) {
        return 0;
    }
    parsed = strtoul(value, &parsed_end, 10);
    *number = (size_t)parsed;
    return parsed_end <= end;
}

static int found_before(const char *from, const char *end, const char *needle)
{
    const char *hit = strstr(from, needle);
    return hit != NULL && hit < end;
}

SourceFile *source_files_get(SourceFiles *files, const char *path)
{
    char resolved[MAX_PATH];
    SourceFile *file;
    Buffer contents;
    size_t index;

    if (path == NULL || path[0] == '<' || !resolve_path(path, resolved)) {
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
    size_t size, index;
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
    }
    result.file = copy_string_range(path, strlen(path));
    result.kind = copy_string_range(kind, strlen(kind));
    result.name = copy_string_range(result_name, strlen(result_name));
    result.parent = parent_path;
    result.tag = tag;
    result.snippet = copy_string_range(source->data + start, finish - start);
    result.start = start;
    result.finish = finish;
    result.tag_number = results->count + 1;
    result.primary = _stricmp(path, primary_path) == 0;
    result.nested = parent != NULL;
    result.typedef_decl = typedef_decl;
    result.commented = commented;
    *LIST_PUSH(results) = result;
}

static const char *aggregate_markers[] = {"\"kind\": \"RecordDecl\"",
                                          "\"kind\": \"EnumDecl\""};

/* Complete struct/union definitions and non-empty enums are data structures. */
static int aggregate_kind(const char *kind, const char *node, const char *end,
                          char *result_kind)
{
    const char *inner = find_direct_property(node, end, "inner");
    const char *properties_end = inner != NULL ? inner : end;
    const char *complete;
    char *tag;
    int found;

    if (strcmp(kind, "EnumDecl") == 0) {
        found = inner != NULL &&
                found_before(inner, end, "\"kind\": \"EnumConstantDecl\"");
        if (found) {
            strcpy(result_kind, "enum");
        }
        return found;
    }
    complete = find_direct_property(node, properties_end, "completeDefinition");
    tag = json_member_string(node, properties_end, "tagUsed");
    found = complete != NULL && strncmp(complete, "true", 4) == 0 && tag != NULL &&
            (strcmp(tag, "struct") == 0 || strcmp(tag, "union") == 0);
    if (found) {
        strcpy(result_kind, tag);
    }
    free(tag);
    return found;
}

/* A typedef wrapping an inline struct/union/enum definition. */
static int find_complete_aggregate_kind(const char *object, const char *end,
                                        char *result_kind,
                                        const JsonObjectIndex *object_index,
                                        const char *json_start)
{
    const char *search = object;

    for (;;) {
        const char *marker = NULL, *hit, *node, *node_end;
        size_t which = 0, index;

        for (index = 0; index < 2; ++index) {
            hit = strstr(search, aggregate_markers[index]);
            if (hit != NULL && hit < end && (marker == NULL || hit < marker)) {
                marker = hit;
                which = index;
            }
        }
        if (marker == NULL) {
            return 0;
        }
        for (node = marker; node > object && *node != '{';) {
            --node;
        }
        if ((node_end = indexed_json_object_end(object_index, node, end,
                                                json_start)) == NULL) {
            return 0;
        }
        if (aggregate_kind(which ? "EnumDecl" : "RecordDecl", node, node_end,
                           result_kind)) {
            return 1;
        }
        search = marker + strlen(aggregate_markers[which]);
    }
}

static int get_source_range(const char *object, const char *end, size_t *start,
                            size_t *finish, const JsonObjectIndex *object_index,
                            const char *json_start)
{
    const char *inner = find_property(object, end, "inner");
    const char *header_end = inner != NULL ? inner : end;
    const char *range = find_property(object, header_end, "range");
    const char *range_end =
        indexed_json_object_end(object_index, range, header_end, json_start);
    const char *begin, *last, *begin_end, *last_end;
    size_t end_offset, token_length;

    if (range_end == NULL) {
        return 0;
    }
    begin = find_property(range, range_end, "begin");
    last = find_property(range, range_end, "end");
    begin_end =
        indexed_json_object_end(object_index, begin, range_end, json_start);
    last_end =
        indexed_json_object_end(object_index, last, range_end, json_start);
    if (!json_number(begin, begin_end, "offset", start) ||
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

    while (cursor < source_size && (source[cursor] == ' ' || source[cursor] == '\t' ||
                                    source[cursor] == '\r' || source[cursor] == '\n')) {
        ++cursor;
    }
    return cursor < source_size && source[cursor] == ';' ? cursor + 1 : finish;
}

/* Parses "<input_path>:LINE:COL: error|warning: expected ..." into 1-based
   line and column; other diagnostics are ignored. */
static int diagnostic_position(const char *line, const char *line_end,
                               const char *input_path, size_t *row, size_t *column)
{
    size_t length = strlen(input_path);
    char *cursor;
    unsigned long parsed_row, parsed_column;

    if ((size_t)(line_end - line) <= length ||
        _strnicmp(line, input_path, length) != 0 || line[length] != ':' ||
        !isdigit((unsigned char)line[length + 1])) {
        return 0;
    }
    parsed_row = strtoul(line + length + 1, &cursor, 10);
    if (*cursor != ':' || !isdigit((unsigned char)cursor[1])) {
        return 0;
    }
    parsed_column = strtoul(cursor + 1, &cursor, 10);
    if (parsed_row == 0 || parsed_column == 0 ||
        (strncmp(cursor, ": error: expected ", 18) != 0 &&
         strncmp(cursor, ": warning: expected ", 20) != 0)) {
        return 0;
    }
    *row = (size_t)parsed_row;
    *column = (size_t)parsed_column;
    return 1;
}

static int has_syntax_error_in_range(const Buffer *diagnostics, const Buffer *source,
                                     const char *input_path, size_t start,
                                     size_t finish)
{
    const char *line = diagnostics->data, *limit = line + diagnostics->length;
    const char *line_end;

    for (; line < limit; line = line_end + (line_end < limit)) {
        size_t row, column, offset = 0, position;

        line_end = find_line_end(line, limit);
        if (!diagnostic_position(line, line_end, input_path, &row, &column)) {
            continue;
        }
        for (position = 1; position < row && offset < source->length;) {
            position += source->data[offset++] == '\n';
        }
        if (position == row && column - 1 <= source->length - offset &&
            offset + column - 1 >= start && offset + column - 1 <= finish) {
            return 1;
        }
    }
    return 0;
}

static int should_scan_file(const Options *options, const char *path)
{
    if (string_list_contains(&options->sources, path)) {
        return !string_list_contains(&options->skip_sources, path);
    }
    return !string_list_contains(&options->skip_headers, path) &&
           (options->all_includes || string_list_contains(&options->scan_headers, path));
}

/* Records the user-defined type names mentioned in a clang qualType string. */
static void collect_type_identifiers(const char *type, StringList *names)
{
    static const char *keywords[] = {
        "auto",     "char",     "const",   "double",  "enum",      "extern",
        "float",    "inline",   "int",     "long",    "register",  "restrict",
        "short",    "signed",   "sizeof",  "static",  "struct",    "typedef",
        "union",    "unsigned", "void",    "volatile", "_Atomic",  "_Bool",
        "_Complex", "_Imaginary"};
    const char *cursor = type, *start;
    size_t index, length;

    while (*cursor != '\0') {
        if (!is_identifier_start(*cursor)) {
            ++cursor;
            continue;
        }
        for (start = cursor++; is_identifier_part(*cursor);) {
            ++cursor;
        }
        length = (size_t)(cursor - start);
        for (index = 0; index < sizeof(keywords) / sizeof(*keywords) &&
                        !word_is(start, length, keywords[index]);) {
            ++index;
        }
        if (index == sizeof(keywords) / sizeof(*keywords)) {
            string_list_add_unique(names, start, length);
        }
    }
}

static char *read_node_type(const char *object, const char *object_end,
                            const JsonObjectIndex *object_index,
                            const char *json_start)
{
    const char *inner = find_direct_property(object, object_end, "inner");
    const char *type = find_direct_property(object, inner != NULL ? inner : object_end, "type");
    const char *type_end = type != NULL
                               ? indexed_json_object_end(object_index, type,
                                                         object_end, json_start)
                               : NULL;

    return type_end != NULL ? json_member_string(type, type_end, "qualType") : NULL;
}

/* On success result_kind is set and, for variables/fields/typedefs, *type_out
   receives the node's qualType (owned by the caller). */
static int node_is_data_structure(const char *kind, const char *object,
                                  const char *object_end, const Buffer *source,
                                  size_t start, size_t finish, const char *name,
                                  char *result_kind, char **type_out,
                                  const JsonObjectIndex *object_index,
                                  const char *json_start)
{
    const char *inner;
    char *type;
    int is_array, has_pointer;

    if (strcmp(kind, "RecordDecl") == 0 || strcmp(kind, "EnumDecl") == 0) {
        return aggregate_kind(kind, object, object_end, result_kind);
    }
    if (strcmp(kind, "VarDecl") != 0 && strcmp(kind, "FieldDecl") != 0 &&
        strcmp(kind, "TypedefDecl") != 0) {
        return 0;
    }
    if ((type = read_node_type(object, object_end, object_index, json_start)) == NULL) {
        return 0;
    }
    is_array = strchr(type, '[') != NULL;
    has_pointer = strchr(type, '*') != NULL;
    if (!is_array) {
        if (strcmp(kind, "TypedefDecl") == 0 &&
            find_complete_aggregate_kind(object, object_end, result_kind,
                                         object_index, json_start)) {
            *type_out = type;
            return 1;
        }
        free(type);
        return 0;
    }
    inner = find_direct_property(object, object_end, "inner");
    if (has_pointer && !has_array_declarator(source, start, finish, name) &&
        !(inner != NULL && found_before(inner, object_end, "\"kind\": \"InitListExpr\""))) {
        free(type);
        return 0;
    }
    strcpy(result_kind, has_pointer ? "pointer-array" : "array");
    *type_out = type;
    return 1;
}

int scan_ast(const Buffer *ast, const Buffer *diagnostics, const char *unit_path,
             const char *primary_path, const Options *options,
             SourceFiles *source_files, Results *results,
             StringList *reachable_types)
{
    static const char marker[] = "\"kind\": \"";
    const char *search = ast->data, *limit = ast->data + ast->length, *kind_value;
    JsonObjectIndex object_index = {0};
    char current_file[MAX_PATH];

    if (strlen(unit_path) >= sizeof(current_file)) {
        return 0;
    }
    strcpy(current_file, unit_path);
    index_json_objects(ast, &object_index);

    while (search < limit && (kind_value = strstr(search, marker)) != NULL &&
           kind_value < limit) {
        const char *object = kind_value, *object_end, *header_end, *location;
        const char *location_end;
        char *kind, *name = NULL, *type = NULL, *explicit_file = NULL;
        char result_kind[32] = {0};
        size_t start, finish;
        SourceFile *source_file;
        Result *parent = NULL;
        int candidate, is_field;

        search = kind_value + sizeof(marker) - 1;
        while (object > ast->data && *object != '{') {
            --object;
        }
        if ((object_end = indexed_json_object_end(&object_index, object, limit,
                                                  ast->data)) == NULL) {
            continue;
        }
        header_end = find_direct_property(object, object_end, "inner");
        if (header_end == NULL) {
            header_end = object_end;
        }
        if ((kind = json_member_string(object, header_end, "kind")) == NULL) {
            continue;
        }
        location = find_direct_property(object, header_end, "loc");
        location_end = indexed_json_object_end(&object_index, location, object_end,
                                               ast->data);
        if (location_end != NULL) {
            explicit_file = json_member_string(location, location_end, "file");
        }
        if (explicit_file != NULL && explicit_file[0] != '\0' && explicit_file[0] != '<') {
            char resolved[MAX_PATH];
            if (resolve_path(explicit_file, resolved)) {
                strcpy(current_file, resolved);
            } else if (strlen(explicit_file) < sizeof(current_file)) {
                strcpy(current_file, explicit_file);
            }
        }
        free(explicit_file);

        /* Large scalar initializers can contain hundreds of thousands of literals. */
        if (strcmp(kind, "InitListExpr") == 0 &&
            !found_before(object, object_end, "\"file\":") &&
            !found_before(object, object_end, "\"kind\": \"RecordDecl\"") &&
            !found_before(object, object_end, "\"kind\": \"EnumDecl\"")) {
            search = object_end;
            free(kind);
            continue;
        }

        if (should_scan_file(options, current_file) &&
            get_source_range(object, object_end, &start, &finish, &object_index,
                             ast->data) &&
            (source_file = source_files_get(source_files, current_file)) != NULL &&
            start < source_file->contents.length &&
            finish <= source_file->contents.length) {
            name = json_member_string(object, header_end, "name");
            candidate = node_is_data_structure(kind, object, object_end,
                                               &source_file->contents, start, finish,
                                               name, result_kind, &type,
                                               &object_index, ast->data);
            is_field = strcmp(kind, "FieldDecl") == 0;
            if (candidate || is_field) {
                parent = find_parent_result(results, current_file, start, finish);
            }
            if (candidate && parent != NULL && parent->typedef_decl &&
                (strcmp(kind, "RecordDecl") == 0 || strcmp(kind, "EnumDecl") == 0)) {
                candidate = 0;
            }
            if (candidate && has_syntax_error_in_range(diagnostics, &source_file->contents,
                                                       current_file, start, finish)) {
                candidate = 0;
            }
            if (candidate) {
                finish = include_trailing_semicolon(source_file->contents.data,
                                                    source_file->contents.length, finish);
                add_result(results, current_file, primary_path, &source_file->contents,
                           result_kind, name, parent, start, finish,
                           strcmp(kind, "TypedefDecl") == 0, 0);
            } else {
                free(type);
                type = is_field ? read_node_type(object, object_end, &object_index,
                                                 ast->data)
                                : NULL;
            }
            /* Remember which types the primary file's declarations reach. */
            if (type != NULL && _stricmp(current_file, primary_path) == 0) {
                if (is_field) {
                    parent = find_parent_result(results, current_file, start, finish);
                }
                if (!is_field || (parent != NULL && (options->scan_nested || !parent->nested))) {
                    collect_type_identifiers(type, reachable_types);
                }
            }
            free(name);
            free(type);
        }
        free(kind);
    }
    free(object_index.spans);
    return 1;
}

static int tag_file_matches(const Result *result, const char *file, size_t length)
{
    const char *candidate = result->file;
    const char *separator = NULL;
    size_t index, candidate_length = strlen(candidate);

    for (index = 0; index < length; ++index) {
        if (file[index] == '/' || file[index] == '\\') {
            separator = file + index;
        }
    }
    if (separator == NULL) {
        const char *last_separator = strrchr(candidate, '\\');
        const char *last_forward_separator = strrchr(candidate, '/');
        if (last_separator == NULL ||
            (last_forward_separator != NULL && last_forward_separator > last_separator)) {
            last_separator = last_forward_separator;
        }
        candidate = last_separator != NULL ? last_separator + 1 : candidate;
        return strlen(candidate) == length && _strnicmp(candidate, file, length) == 0;
    }

    if (length > candidate_length) {
        return 0;
    }
    candidate += candidate_length - length;
    for (index = 0; index < length; ++index) {
        char left = candidate[index], right = file[index];
        if (left == '/') {
            left = '\\';
        }
        if (right == '/') {
            right = '\\';
        }
        if (tolower((unsigned char)left) != tolower((unsigned char)right)) {
            return 0;
        }
    }
    return candidate == result->file || candidate[-1] == '\\' || candidate[-1] == '/';
}

static int parse_tag_number(const char **cursor, const char *end, size_t *number)
{
    size_t value = 0;
    const char *position = *cursor;

    if (position < end && *position == '#') {
        ++position;
    }
    if (position == end || !isdigit((unsigned char)*position)) {
        return 0;
    }
    while (position < end && isdigit((unsigned char)*position)) {
        size_t digit = (size_t)(*position - '0');
        if (value > (SIZE_MAX - digit) / 10) {
            return 0;
        }
        value = value * 10 + digit;
        ++position;
    }
    *cursor = position;
    *number = value;
    return 1;
}

static int tag_selector_atom_matches(const Result *result, const char *start,
                                     const char *end)
{
    const char *cursor = start, *range;
    size_t lower, upper;

    if ((size_t)(end - start) == strlen(result->tag) &&
        memcmp(start, result->tag, (size_t)(end - start)) == 0) {
        return 1;
    }
    if (end - start >= 2 && *start == '[' && end[-1] == ']') {
        ++start;
        --end;
        range = start;
        while (range + 1 < end && !(range[0] == '.' && range[1] == '.')) {
            ++range;
        }
        if (range + 1 < end) {
            cursor = start;
            if (!parse_tag_number(&cursor, range, &lower) ||
                cursor != range) {
                return 0;
            }
            cursor = range + 2;
            if (!parse_tag_number(&cursor, end, &upper) || cursor != end) {
                return 0;
            }
            return lower <= result->tag_number && result->tag_number <= upper;
        }
    }
    cursor = start;
    return parse_tag_number(&cursor, end, &lower) && cursor == end &&
           lower == result->tag_number;
}

static int tag_selector_matches(const Result *result, const char *selector)
{
    const char *start = selector, *end = selector + strlen(selector), *cursor;

    while (start < end && isspace((unsigned char)*start)) {
        ++start;
    }
    while (end > start && isspace((unsigned char)end[-1])) {
        --end;
    }
    if (start == end) {
        return 0;
    }
    if ((size_t)(end - start) == strlen(result->tag) &&
        memcmp(start, result->tag, (size_t)(end - start)) == 0) {
        return 1;
    }

    for (cursor = start; cursor < end; ++cursor) {
        if (*cursor == ':' && cursor + 1 < end &&
            (cursor[1] == '#' || cursor[1] == '[' || cursor[1] == '(')) {
            if (!tag_file_matches(result, start, (size_t)(cursor - start))) {
                return 0;
            }
            start = cursor + 1;
            break;
        }
    }
    while (start < end && isspace((unsigned char)*start)) {
        ++start;
    }
    while (end > start && isspace((unsigned char)end[-1])) {
        --end;
    }
    if (end - start >= 2 && *start == '(' && end[-1] == ')') {
        ++start;
        --end;
    }

    cursor = start;
    while (cursor < end) {
        const char *token;
        while (cursor < end &&
               (isspace((unsigned char)*cursor) || *cursor == ',')) {
            ++cursor;
        }
        token = cursor;
        while (cursor < end &&
               !isspace((unsigned char)*cursor) && *cursor != ',') {
            ++cursor;
        }
        if (token < cursor && tag_selector_atom_matches(result, token, cursor)) {
            return 1;
        }
    }
    return 0;
}

static int result_is_selected(const Result *result, const Options *options,
                              const StringList *reachable_types)
{
    size_t index;

    if (result->nested && !options->scan_nested) {
        return 0;
    }
    if (!result->primary && string_list_contains(&options->sources, result->file) &&
        !options->all_sources &&
        !string_list_find(reachable_types, result->name, strlen(result->name), 0)) {
        return 0;
    }
    for (index = 0; index < options->include_tags.count &&
                    !tag_selector_matches(result, options->include_tags.items[index]);) {
        ++index;
    }
    if (options->include_tags.count > 0 && index == options->include_tags.count) {
        return 0;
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
    size_t index, count = 0;

    for (index = 0; index < results->count; ++index) {
        const Result *result = &results->items[index];
        if (!result_is_selected(result, options, reachable_types)) {
            continue;
        }
        printf("%s[#%zu] %s%s\n", count++ > 0 ? "\n" : "", result->tag_number,
               result->tag, result->commented ? " (comment)" : "");
        if (result->commented) {
            puts("/*\n...");
        }
        fwrite(result->snippet, 1, strlen(result->snippet), stdout);
        putchar('\n');
        if (result->commented) {
            puts("...\n*/");
        }
    }
    if (count == 0) {
        puts("no data structure information found");
    }
}
