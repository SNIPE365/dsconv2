#ifndef DSCONV2_INTERNAL_H
#define DSCONV2_INTERNAL_H

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#error DSCONV2 currently supports Windows only.
#endif

typedef struct {
    char *data;
    size_t length;
} Buffer;

typedef struct {
    char **items;
    size_t count;
    size_t capacity;
} StringList;

typedef struct {
    StringList sources;
    StringList include_dirs;
    StringList defines;
    StringList scan_headers;
    StringList skip_headers;
    StringList skip_sources;
    StringList include_tags;
    StringList exclude_tags;
    int all_sources;
    int all_includes;
    int scan_nested;
    int scan_conditionals;
    int scan_comments;
} Options;

typedef struct {
    char *path;
    Buffer contents;
} SourceFile;

typedef struct {
    SourceFile *items;
    size_t count;
    size_t capacity;
} SourceFiles;

typedef struct {
    char *file;
    char *kind;
    char *name;
    char *parent;
    char *tag;
    char *snippet;
    size_t start;
    size_t finish;
    size_t tag_number;
    size_t line;
    size_t column;
    int primary;
    int nested;
    int typedef_decl;
    int commented;
} Result;

typedef struct {
    Result *items;
    size_t count;
    size_t capacity;
} Results;

int read_file(const char *path, Buffer *buffer);
char *copy_string_range(const char *start, size_t length);
int string_list_add(StringList *list, const char *value);
int string_list_contains(const StringList *list, const char *value);
void string_list_free(StringList *list);
int resolve_path(const char *path, char resolved[MAX_PATH]);
int is_identifier_start(char character);
int is_identifier_part(char character);

SourceFile *source_files_get(SourceFiles *files, const char *path);
int source_line_column(const Buffer *source, size_t offset, size_t *line,
                       size_t *column);
int result_add(Results *results, const char *file, const char *kind,
               const char *name, const char *parent, size_t start,
               size_t finish, size_t line, size_t column, const char *snippet,
               size_t snippet_length, int primary, int nested,
               int typedef_decl, int commented);
Result *find_parent_result(Results *results, const char *file, size_t start,
                           size_t finish);
char *build_parent_path(const Result *parent);
int has_array_declarator(const Buffer *source, size_t start, size_t finish,
                         const char *name);

int run_clang(const char *input_path, const Options *options, Buffer *ast,
              Buffer *diagnostics);
int scan_ast(const Buffer *ast, const Buffer *diagnostics,
             const char *unit_path, const char *primary_path,
             const Options *options, SourceFiles *source_files,
             Results *results, StringList *reachable_types);
void print_results(const Results *results, const Options *options,
                   const StringList *reachable_types);
int scan_source_fallback(const char *path, const char *primary_path,
                         const Buffer *source, const Options *options,
                         Results *results);

#endif
