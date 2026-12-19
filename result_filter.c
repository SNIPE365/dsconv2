#include "dsconv2_internal.h"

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

typedef struct {
    size_t value;
    int from_end;
} TagNumber;

static int parse_tag_number(const char **cursor, const char *end,
                            TagNumber *number)
{
    size_t value = 0;
    const char *position = *cursor;
    int from_end = 0;

    if (position < end && *position == '#') {
        ++position;
    }
    if (position < end && *position == '-') {
        from_end = 1;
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
    if (from_end && value == 0) {
        return 0;
    }
    *cursor = position;
    number->value = value;
    number->from_end = from_end;
    return 1;
}

static int resolve_tag_number(TagNumber number, size_t file_count,
                              size_t *resolved)
{
    if (number.from_end) {
        if (number.value > file_count) {
            return 0;
        }
        *resolved = file_count - number.value + 1;
    } else {
        *resolved = number.value;
    }
    return 1;
}

static int tag_selector_atom_matches(const Result *result, const char *start,
                                     const char *end, size_t file_count)
{
    const char *cursor = start, *range;
    size_t lower, upper;
    TagNumber lower_number, upper_number;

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
            if (!parse_tag_number(&cursor, range, &lower_number) ||
                cursor != range) {
                return 0;
            }
            cursor = range + 2;
            if (!parse_tag_number(&cursor, end, &upper_number) || cursor != end ||
                !resolve_tag_number(lower_number, file_count, &lower) ||
                !resolve_tag_number(upper_number, file_count, &upper)) {
                return 0;
            }
            return lower <= result->tag_number && result->tag_number <= upper;
        }
    }
    cursor = start;
    return parse_tag_number(&cursor, end, &lower_number) && cursor == end &&
           resolve_tag_number(lower_number, file_count, &lower) &&
           lower == result->tag_number;
}

static int tag_selector_matches(const Result *result, const char *selector,
                                size_t file_count)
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
        if (token < cursor &&
            tag_selector_atom_matches(result, token, cursor, file_count)) {
            return 1;
        }
    }
    return 0;
}

static size_t result_file_count(const Results *results, const Result *result)
{
    size_t index, count = 0;

    for (index = 0; index < results->count; ++index) {
        if (_stricmp(results->items[index].file, result->file) == 0) {
            ++count;
        }
    }
    return count;
}

static int result_is_selected(const Result *result, size_t file_count,
                              const Options *options,
                              const StringList *reachable_types)
{
    size_t index;

    if (result->nested && !options->scan_nested) {
        return 0;
    }
    if (!result->primary && string_list_contains(&options->sources, result->file) &&
        !options->all_sources &&
        !(options->stdin_mode && options->sources.count > 1) &&
        !string_list_find(reachable_types, result->name, strlen(result->name), 0)) {
        return 0;
    }
    for (index = 0; index < options->include_tags.count &&
                    !tag_selector_matches(result, options->include_tags.items[index],
                                          file_count);) {
        ++index;
    }
    if (options->include_tags.count > 0 && index == options->include_tags.count) {
        return 0;
    }
    for (index = 0; index < options->exclude_tags.count; ++index) {
        if (tag_selector_matches(result, options->exclude_tags.items[index],
                                 file_count)) {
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
        if (!result_is_selected(result, result_file_count(results, result),
                                options, reachable_types)) {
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
