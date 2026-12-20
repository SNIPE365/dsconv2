#include "dsconv2_internal.h"

static int
tag_file_matches(const Result *result,
                 const char *file,
                 size_t length)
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

static (int,
        const char *,
        TagNumber)
parse_tag_number(const char *start,
                 const char *end)
{
    size_t value = 0;
    const char *position = start;
    int from_end = 0;
    TagNumber number = {0, 0};

    if (position < end && *position == '#') {
        ++position;
    }
    if (position < end && *position == '-') {
        from_end = 1;
        ++position;
    }
    if (position == end || !isdigit((unsigned char)*position)) {
        return 0, start, (TagNumber){0, 0};
    }
    while (position < end && isdigit((unsigned char)*position)) {
        size_t digit = (size_t)(*position - '0');
        if (value > (SIZE_MAX - digit) / 10) {
            return 0, start, (TagNumber){0, 0};
        }
        value = value * 10 + digit;
        ++position;
    }
    if (from_end && value == 0) {
        return 0, start, (TagNumber){0, 0};
    }
    number.value = value;
    number.from_end = from_end;
    return 1, position, number;
}

static (int,
        size_t)
resolve_tag_number(TagNumber number,
                   size_t file_count)
{
    if (number.from_end) {
        if (number.value > file_count) {
            return 0, 0;
        }
        return 1, file_count - number.value + 1;
    }
    return 1, number.value;
}

static int
tag_selector_atom_matches(const Result *result,
                          const char *start,
                          const char *end,
                          size_t file_count)
{
    const char *cursor, *range;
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
            {
                struct dsconv_generated_return_parse_tag_number parsed_lower =
                    parse_tag_number(start, range);
                if (!parsed_lower.dsconv_value_0 ||
                    parsed_lower.dsconv_value_1 != range) {
                    return 0;
                }
                lower_number = parsed_lower.dsconv_value_2;
            }
            {
                struct dsconv_generated_return_parse_tag_number parsed_upper;
                struct dsconv_generated_return_resolve_tag_number resolved_lower;
                struct dsconv_generated_return_resolve_tag_number resolved_upper;

                cursor = range + 2;
                parsed_upper = parse_tag_number(cursor, end);
                if (!parsed_upper.dsconv_value_0 ||
                    parsed_upper.dsconv_value_1 != end) {
                    return 0;
                }
                upper_number = parsed_upper.dsconv_value_2;
                resolved_lower = resolve_tag_number(lower_number, file_count);
                resolved_upper = resolve_tag_number(upper_number, file_count);
                if (!resolved_lower.dsconv_value_0 ||
                    !resolved_upper.dsconv_value_0) {
                    return 0;
                }
                lower = resolved_lower.dsconv_value_1;
                upper = resolved_upper.dsconv_value_1;
            }
            return lower <= result->tag_number && result->tag_number <= upper;
        }
    }
    {
        struct dsconv_generated_return_parse_tag_number parsed =
            parse_tag_number(start, end);
        struct dsconv_generated_return_resolve_tag_number resolved;

        if (!parsed.dsconv_value_0 || parsed.dsconv_value_1 != end) {
            return 0;
        }
        resolved = resolve_tag_number(parsed.dsconv_value_2, file_count);
        return resolved.dsconv_value_0 &&
               resolved.dsconv_value_1 == result->tag_number;
    }
}

static int
tag_selector_matches(const Result *result,
                     const char *selector,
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

static size_t
result_file_count(const Results *results,
                  const Result *result)
{
    size_t index, count = 0;

    for (index = 0; index < results->count; ++index) {
        if (_stricmp(results->items[index].file, result->file) == 0) {
            ++count;
        }
    }
    return count;
}

static int
result_is_selected(const Result *result,
                   size_t file_count,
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

void
print_results(const Results *results,
              const Options *options,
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
