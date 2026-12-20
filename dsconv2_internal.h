#ifndef DSCONV2_INTERNAL_H
#define DSCONV2_INTERNAL_H

#include <ctype.h>
#include <stddef.h>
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

    Buffer *items;

    size_t count,
           capacity;

} BufferList;

typedef struct {

    char **items;

    size_t count, 
           capacity;

} StringList;

typedef struct {

    StringList sources,
               include_dirs,
               defines,
               scan_headers,
               skip_headers,
               skip_sources,
               include_tags,
               exclude_tags;

    Buffer stdin_source;
    BufferList stdin_segments;
    size_t stdin_source_count;

    int all_sources,
        all_includes,
        scan_nested,
        scan_conditionals,
        scan_comments;

    int verbose,
        stdin_mode,
        interactive_mode,
        skip_missing;

} Options;

typedef struct {

    char *path;
    Buffer contents;

} SourceFile;

typedef struct {

    SourceFile *items;

    size_t count,
           capacity;

} SourceFiles;

typedef struct {

    char *file,
         *kind,
         *name,
         *parent,
         *tag,
         *snippet;

    size_t start,
           finish,
           tag_number,
           line,
           column;

    int primary,
        nested,
        typedef_decl,
        commented;

} Result;

typedef struct {

    Result *items;

    size_t count,
           capacity;

} Results;

/* Appends a slot to a {items, count, capacity} list and yields its address. */
#define LIST_PUSH(list)                                                       \
    (((list)->count == (list)->capacity                                       \
          ? (list)->items = xrealloc(                                         \
                (list)->items,                                                \
                ((list)->capacity = (list)->capacity ? (list)->capacity * 2   \
                                                     : 8) *                   \
                    sizeof(*(list)->items))                                   \
          : (list)->items),                                                   \
     &(list)->items[(list)->count++])

void
*xrealloc(void *ptr,
          size_t size); /* exits on out-of-memory */

(int,
 Buffer)
read_file(const char *path);

char
*copy_string_range(const char *start,
                   size_t length);

int
string_list_find(const StringList *list,
                 const char *value,
                 size_t length,
                 int ignore_case);

int
string_list_contains(const StringList *list,
                     const char *value);

void
string_list_add(StringList *list,
                const char *value);

void
string_list_add_unique(StringList *list,
                       const char *value,
                       size_t length);

void
string_list_free(StringList *list);

char
*resolve_path(const char *path);

int
is_identifier_start(char character);

int
is_identifier_part(char character);

int
word_is(const char *word,
        size_t length,
        const char *expected);

const char
*find_line_end(const char *line,
               const char *end);

int
parse_options(int argc,
              char **argv,
              Options *options);

void
add_stdin_source(SourceFiles *source_files,
                 Options *options);

int
process_unit(const char *unit_path,
             const char *primary_path,
             const Options *options,
             SourceFiles *source_files,
             Results *results,
             StringList *reachable_types);

SourceFile
*source_files_get(SourceFiles *files,
                  const char *path);

(size_t,
 size_t)
source_line_column(const Buffer *source,
                   size_t offset);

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
           int commented);

Result
*find_parent_result(Results *results,
                    const char *file,
                    size_t start,
                    size_t finish);

(int,
 Buffer,
 Buffer)
run_clang(const char *input_path,
          const Options *options,
          const Buffer *stdin_source);

int
scan_ast(const Buffer *ast,
         const Buffer *diagnostics,
         const char *unit_path,
         const char *primary_path,
         const Options *options,
         SourceFiles *source_files,
         Results *results,
         StringList *reachable_types);

void
print_results(const Results *results,
              const Options *options,
              const StringList *reachable_types);

void
scan_source_fallback(const char *path,
                     const char *primary_path,
                     const Buffer *source,
                     const Options *options,
                     Results *results);

#endif
