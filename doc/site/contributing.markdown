^title Contributing

Goldcrest is small enough to be read in a few evenings, and that is the best way
to start: `src/include/goldcrest.hpp` is what a host sees, `src/vm` is the
compiler and the virtual machine, and `src/optional` has the "random" and "meta"
modules.

## Building and testing

[Getting started](getting-started.html#building-goldcrest) tells what it takes to
build Goldcrest. After a change, build it and run all the tests:

    $ cmake --build build
    $ ctest --test-dir build

Most of the tests are scripts in `test/`. To run only some of them, name a directory
or the beginning of a file in there:

    $ python util/test.py --app build/goldcrest_test language/assignment

### Writing a test

A test says what it expects in its comments, so what it checks is next to the line
that does it:

<pre class="snippet">
System.print(1 + 2) // expect: 3
</pre>

There is also `// expect error` for a line that does not compile, and
`// expect runtime error: ` with the message. Every change of what Goldcrest does needs
a test, and every fixed bug too: one that fails without the fix.

### Other ways to build it

Bugs in a virtual machine like to hide. These CMake options make them show, and
all the tests should pass with each:

* `GOLDCREST_ASSERTIONS` checks the invariants of the VM while it runs.
* `GOLDCREST_GC_STRESS` collects garbage on every allocation. It finds objects
  that nothing keeps alive, and is very slow.
* `GOLDCREST_SEPARATE_OBJECTS` gives each object an allocation of its own, so
  that AddressSanitizer sees when one is used after it was freed.
* `GOLDCREST_PLAIN_VALUES` stores values as structs, for platforms where [NaN
  tagging][] is not possible.

[nan tagging]: performance.html#a-compact-value-representation

### Fuzzing

There is a fuzzer for [AFL++][], which starts from the tests and looks for scripts
that crash the VM. `test/fuzz/fuzz.cpp` says how to build it, and then this runs it
on all cores:

    $ python3 util/fuzz.py build/fuzz/goldcrest_fuzz --minutes 10

It is worth running after a change to the compiler, the interpreter loop or the
garbage collector. A crash that it finds gets a test.

[afl++]: https://aflplus.plus

## Changing the code

Please follow the style of the code around yours: `camelCase` names, `{` on a line of
its own, two spaces of indentation, and lines of about 80 columns. Comments tell why
something is the way it is, and what one could get wrong.

Goldcrest tries hard to stay small. Before you add something to the language, think
of whether a method or a module could do it instead.

What a user of Goldcrest notices goes to `CHANGELOG.md`, under "Unreleased". If it is
not obvious how to use it, it needs a place in this documentation too.

## Changing the documentation

This site is written in [Markdown][] and lives in `doc/site`. A Python script turns it
into HTML in `build/docs`. It needs the `markdown` package:

    $ pip install markdown
    $ python util/generate_docs.py

With `--watch` it goes on and converts a page again when you save it. With `--serve`
it also shows the site at `http://localhost:8000`, and converts what has changed when
you reload a page.

Every push to `main` runs the tests and puts the site online. `.github/workflows/ci.yml`
says how.

The [page to try Goldcrest](try) runs the real VM, compiled to WebAssembly. After a
change to the VM, the page needs a new build. With [Emscripten][] installed, this makes
it:

    $ emcmake cmake -S . -B build/web -DCMAKE_BUILD_TYPE=Release
    $ cmake --build build/web

[markdown]: https://daringfireball.net/projects/markdown/
[emscripten]: https://emscripten.org
