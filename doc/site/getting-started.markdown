^title Getting Started

Goldcrest is a library, not a standalone application: a virtual machine that is
[embedded][] in a larger host application and runs its scripts. It has no
dependencies beyond the C++ standard library.

## Building Goldcrest

It takes CMake 4 and a compiler for C++26. In a project that uses CMake, add
Goldcrest as a subdirectory and link to it:

    add_subdirectory(goldcrest)
    target_link_libraries(my_app PRIVATE goldcrest)

With any other build, compile the files in `src/vm` and `src/optional` as a part of
the application. `src/include` is the only directory that its own code needs in the
include path.

On its own, Goldcrest also builds its test suite:

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build

## Trying out the language

That leaves `goldcrest_test` in `build/`, which runs the tests and any simple
script:

    $ build/goldcrest_test hello.crest

Once you have that, it's time to [learn the language](syntax.html), and then to read
the [embedding guide][embedded].

Goldcrest is a fork of [Wren][], and there is a [page for those who come from
it](coming-from-wren.html). The [command-line tool](cli) and the
[page to try it in the browser](try) are Wren's: they do not know what Goldcrest
has added.

[embedded]: embedding
[wren]: https://wren.io
