# Multi-return source pipeline

Build the two tools with `build_backend.bat`, then run:

```bat
backend.exe -Iinclude -DPLATFORM_WINDOWS source.c
preprocessor.exe processed\source.c
gcc -std=c11 processed\source.c
```

Run the end-to-end checks with `tests\test_multi_return.bat`.

The DSConv application build in `make.bat` now runs this pipeline for its
translation units. `run_clang` is the first DSConv function migrated: it
returns the success flag, AST buffer, and diagnostics buffer as three struct
fields, which its caller consumes by generated field name.

`backend.exe` runs GCC's C preprocessor (`gcc -E -P`) before transforming the
source, so macro-generated declarations are expanded first. Pass the same
include directories, defines, and forced includes used for the source via
GCC-style options such as `-Ipath`, `-Dname=value`, `-Uname`, or
`-include header.h`.

`backend.exe` writes transformed sources under `processed`, preserving the
input path below that directory. Run it for every translation unit that uses
the extension. Included headers are expanded into each processed translation
unit by GCC, so they do not need to be passed separately. `preprocessor.exe`
rewrites the generated markers in place; compile the processed files rather
than the originals.

A multi-return function starts with a parenthesized list of abstract value
types, followed by its usual function declarator:

```c
(int (*)[2], int) make_values(void)
{
    static int values[2];
    return &values, 7;
}
```

Single-return functions keep ordinary C syntax and do not parenthesize their
return type.

The backend emits a named struct with generated fields
`dsconv_value_0`, `dsconv_value_1`, and so on. In a multi-return function,
top-level commas in a `return` statement separate returned values and must
match the declared count. Parenthesize comma expressions that are intended to
be a single value, for example `return (next(), value), status;`.

The generated C function returns this struct by value. The C compiler applies
the target ABI: small structs may be returned in registers, while larger
structs may use caller-provided return storage through a hidden pointer. The
transformer does not heap-allocate the result or select a separate
output-parameter ABI; this preserves the source API and leaves target-specific
return lowering to the compiler.

The function's ordinary C control flow remains unchanged. Each multi-value
`return` is lowered to a C compound literal of the generated struct type.
Function parameters are independent of the number of return fields. Use
pointer-to-array or pointer-to-function types when those are the returned
values; C struct members cannot themselves have function or array type.

The transformer recognizes the extension in file-scope function declarations
and definitions after macro expansion. It uses a token-aware source scan rather
than a complete C grammar parser; unusual declarator extensions may still need
focused tests. Use GCC/Clang-compatible declaration attributes. The output uses
C99 compound literals, so compile in C99 mode or newer.
