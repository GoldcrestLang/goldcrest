# Changelog

All notable changes to Goldcrest are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/2.0.0/),
and this project adheres to
[Semantic Versioning](https://semver.org/spec/v2.0.0.html). What the version
covers is the language with its core library, and the embedding API in
`goldcrest.hpp`; the VM's own headers may change at any time.

Goldcrest is a fork of [wren-lang/wren][upstream], made at [`99d2f0b8`][base], its
main branch on 2025-11-19, with a git history of its own. The versions from 0.1.0 to
0.4.0 below are Wren's, described in its own words and sections. Goldcrest counts on
from there.

## [Unreleased]

## [0.5.0] - 2026-12-17

The first version under a name of its own. The VM and its API move to C++, and a
script can no longer hang its host or use up its memory by recursing.

### Added

- Errors about a name that does not exist say which one was probably meant:
  "List does not implement 'cout'. Did you mean 'count'?" They also list the
  methods with the same name and other parameters, and tell when the method is
  one of the class and not of its instances, when a method of a class uses a
  lowercase variable of the module, and when a class of another module is not
  imported. A script sees the longer text in `Fiber.error`.
- `goldcrest::nearest()`, for a host to suggest a name the same way.
- Named arguments: `Window.new("Help", width: 400, height: 300)`. They come last
  and are a single argument, a map:
  `Window.new("Help", {"width": 400, "height": 300})`. Any method that takes a map
  of options can be called like this.
- Formats in interpolation: `"%.2(price)"` is the number with two decimals,
  `"%8(name)"` the text at least 8 characters wide, `"%04x(n)"` hexadecimal. They are
  like those of `std::format`. `Num.format()` and `String.format()` take the same.
- Assignment operators: `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=` and
  `>>=`, on variables, fields, setters and subscripts. `a += b` is `a = a + b`,
  except that what comes before the last name or subscript is evaluated once:
  `next().count += 1` calls `next()` once.
- `Options::interrupt`, for a host to stop a script that never returns: the VM
  asks it every few thousand loop iterations and calls whether the script may go
  on, and tells it for how long that has been running.
- A C++ function becomes a foreign method with `method<"name", function>()`, which
  checks the arguments and converts them and the answer. `Options::bind()` takes a
  table of those for a class.
- `Vm::frames()`, for a foreign method to find out which lines called it.
- A CMake build: `add_subdirectory()` gives the target `goldcrest`. It also works
  with Emscripten, which is how the page to try Goldcrest in the browser is made.

### Changed

- **Breaking:** the fork is called Goldcrest. Its scripts do not run on Wren, so
  they should not look as if they did: they end in `.crest`. The header is
  `goldcrest.hpp`, the namespace and the CMake target are `goldcrest`, and `WREN_`
  in the names of macros and options is `GOLDCREST_`.
- **Breaking:** the VM and its API are C++26, and a program in C can no longer link
  to it. `wren.h` is gone, and there is a class for what was in it:
  - A `Vm` is made from `Options` and frees itself. Its members are what the
    `wren...()` functions were: `vm.interpret()` for `wrenInterpret()`,
    `vm.ensureSlots()` for `wrenEnsureSlots()`.
  - `vm.get<T>()`, `vm.set()` and `vm.holds<T>()` are for a slot of any type, where
    there was a function for each. `set()` also makes a list of any range.
  - `vm.call()` can be given the receiver and the arguments.
  - A `Handle` releases itself.
  - `interpret()` and `call()` return a `std::expected`, which the compiler warns
    about if it is not looked at.
  - `Options` has `std::function`s for the callbacks of `WrenConfiguration`. They
    take `std::string_view`s, not the VM, and return what they found by value:
    `load` and `resolve` a string, with nothing to free.
  - The user data is the `host` in `Options`, and stays what it was set to.
- A string with a zero byte in it is printed whole, not only up to there.
- A map is iterated over in the order its keys were added, and so are its `keys`,
  its `values` and the attributes of a class. The order used to be arbitrary. A
  new value leaves the key in its place, a key removed and added again is the
  last one.
- Removing keys from a map while iterating over it skips no entry and repeats
  none.
- `List.sort()` is stable: elements that are neither before the other stay in the
  order they were. It is a merge sort now; the quicksort before it took time
  proportional to the square of the length for a list that was in order already.
- Loops of the core library that went through everything one by one, or copied
  the string so far for every next piece, no longer do: `join()`, and with it
  string interpolation and the `toString` of lists and maps, `replace()` and `*` of
  a string, `contains()` of a list and of a map's keys, and `count` and
  `contains()` of a range. Searching a string for a single character is faster
  too, and so is compiling a program with many names.
- Arithmetic, comparisons, subscripts and `for` loops on numbers, strings, lists
  and ranges no longer go through a method call, and every other call does a
  little less: scripts that mostly calculate take about two thirds of the time,
  others nine tenths. They behave as before.
- Objects of up to 256 bytes are made in blocks of 16 KB, where each used to have
  an allocation of its own, and take 8 bytes less. Scripts that make many objects,
  like strings, instances, closures and fibers, take from three fifths to nine
  tenths of the time, and so does collecting garbage. `Options::reallocate` is asked
  for the blocks. Foreign objects that are collected together are finalized in no
  particular order; it was the newest first.
- A map whose keys are whole numbers in a row is several times faster when it is
  large: such keys have neighboring places in its hash table. Keys that have many
  low bits in common, like multiples of 1024, are as fast as any other.
- Recursion without an end is the runtime error "Stack overflow.", at 65536
  calls in one fiber, where it used to take all the memory there is.
- The stack trace of an error is cut to 20 calls from each end when it has more
  than 40.

### Removed

- **Breaking:** the make, Visual Studio and Xcode projects and the amalgamated
  single-file build. Use the CMake build, or compile `src/vm` and `src/optional`.

### Fixed

- A function called with more arguments than it takes found them in its local
  variables: in `Fn.new {|a| var b = 10 ... }.call(1, 2)` b was 2.
- A foreign method or an allocator that asked for more slots than its fiber had
  room for left its caller reading the old, freed stack.
- An allocator that used more slots than it had arguments broke the call of the
  constructor: "Null does not implement 'init new()'."
- Constructing an object of a foreign class whose host gave no allocator is a
  runtime error; it crashed.
- A closure that outlives its fiber read freed memory: when the fiber was never
  resumed, or aborted, and then collected, the variables the closure shares with
  it turned into whatever came next. The closure now keeps the fiber.
- Crashes of fibers after a `transfer()`: when a fiber called itself or one that
  waits for it, which is the error it is without the transfer, and when a fiber
  went back to a caller that had ended in the meantime. It has no caller then.
- A function with a parameter that starts with a transfer to its own fiber got the
  argument a second time, and read the wrong variables from there on.
- A fiber that yielded a value without a caller, and that the host resumes later
  with another script, had that value in its stack and read the wrong variables.
- Crashes when garbage was collected at a bad moment: after the host asked for
  slots and before it filled them, at the first tokens of a source, while a
  compiler was being set up, and in the attributes of a class or a method.
- A module could be freed while its functions were still in use.
- Strings spanning lines had `\r\n` in them in a file with Windows line ends.
  They have `\n` whatever the file has.
- Using more than 65535 different method names is a compile error; calls went to
  the wrong methods.
- A source that ends inside a string right after a `%` or a `\`, or in `"""`, was
  read past its end. It is a compile error, as for any other unfinished string.
- A raw string that ends right after its first line break, without the closing
  `"""`, was read past its end, too.
- A Unicode escape over the last code point, like `"\U00110000"`, is a compile
  error. It was nothing in the string, or wrong bytes from `"\U80000000"` on.
- A range of a string with bytes that are not UTF-8 had whatever was in memory in
  the place of those. They are in it as they are, so `string[0..-1]` is always the
  whole string. Iterating over a string does not leave any out either.
- `List.filled()`, `String.fromCodePoint()`, `String.fromByte()`, seeds of `Random`
  and bitwise operators did not expect numbers that are too large for an integer,
  infinity among them: what came out depended on the processor.
- `indexOf()`, `contains()`, `replace()` and `split()` wrote past the end of an
  array when what they look for has the byte 0xFF in it.
- Code at the limits of the compiler wrote or read outside its arrays: a function
  that closes over more than 256 variables and a call with far too many arguments
  are compile errors, a `for` loop in a function with 254 local variables too, and
  so is a method defined twice in a class with a long name.
- Code that nests very deeply, like thousands of parentheses or a few hundred
  functions in each other, used up the stack of the host, which crashed. More than
  512 levels are a compile error; a function takes 16 of them.
- A jump over 65536 bytes of code, or a loop with a condition that long, is a
  compile error; it went to the wrong place.
- A superclass that only the class statement refers to, as in
  `class A is (f.call()) {}`, and the name of a class being compiled could be
  collected too early.
- Bitwise operators on negative numbers give the same result on every processor.
  It was undefined, and other on ARM than on x86. A shift by 32 or more takes the
  number of bits modulo 32.

## [0.4.0] - 2021-04-08

### Language
- Add `continue` keyword
- Add `as`: `import "..." for Name as OtherName`
- Add Support positive sign in scientific notation
- Add Fiber.try(value) to complement Fiber.call(value)
- Allow `.` to be on a different line (for fluent/builder APIs)

### Modules
- Random: Random.sample optimizations
- List:
  - add `list.sort()` and `list.sort {|a, b| ... }` (quicksort)
  - add `list.swap(index0, index1)` for swapping elements within a list
  - add `list.indexOf(value)` for finding values in a list
- Num:
  - add `Num.tau`
  - add `Num.nan`
  - add `Num.infinity`
  - add `min(other)`
  - add `max(other)`
  - add `clamp(min, max)`
  - add `exp`
  - add `log2`

### Fixes
- Fix stack corruption related to `Fn` calls
- Fix a byte offset bug in CODE_IMPORT_VARIABLE
- Fix some stack corruptions related to multiple wrenInterpret calls
- Fixed crash when GC collects module during import
- Fix `Bool`, `Num` and `Null` allowing subclassing, which is invalid

### API
- BREAKING: Add `userData` to `wrenReallocateFn`
- BREAKING: Add `WrenLoadModuleResult` which has a `onComplete` callback, allowing freeing module strings
- Add `wrenHasVariable` and `wrenHasModule` queries, for use with `wrenGetVariable`
- Add `wrenSetListElement` to complement `wrenGetListElement`, and allow negative index for both
- Add Map functions to API
  - wrenSetSlotNewMap
  - wrenGetMapCount
  - wrenGetMapContainsKey
  - wrenGetMapValue
  - wrenSetMapValue
  - wrenRemoveMapValue

### Other
- build; add util/generate_docs.py for regenerating project files
- vm; Allow computed goto when using clang on Windows
- vm; WREN_MAX_TEMP_ROOTS default is 8 (instead of 5)
- vm; GC debug times are printed in milliseconds, not seconds

## [0.3.0] - 2020-06-05

0.3.0 is a fairly specific release, aimed at fixing build issues across platforms,
streamlining the process for new users and making embedding easier.
This is a stepping stone for working on language features and improving the VM,
hacking on the docs and the VM is simpler than ever!

Builds now work out of the box on all primary platforms.
Previously there was issues on Windows and other platforms due to unix-ey workflows being the default.

All the python scripts have also been fixed and updated (to python 3), and work consistently
across all platforms out of the box too (including the tests, benchmarks, metrics etc).
Like before, there was some things that didn't hold up on Windows or Mac. Fixed!

A lot of work has been done to also clarify the distinction between the CLI project and the VM,
as well as [move the CLI to its own repo](https://github.com/wren-lang/wren-cli/)!
This removes a lot of code that wasn't being used, and also been clarified the project structure.

Docs have also had a clean up, and a new page to try Wren directly on the doc page was added.

### Language/VM

- CLI moved to own repo
- Use premake for project generation, see projects/
- Fix builds across platforms. "Just works" on all primary platforms.
- Fix amalgamated script generator and amalgamated build
- Fix unicode parsing and other issues in all python scripts
- All python scripts are python3 now, and run on all platforms correctly
- Test runner isolated and unified for VM tests
- Remove SASS and Pygments requirements from docs, just python now
- Updated docs to clarify VM/CLI split
- Added Try page for running wren code in the docs

## [0.2.0] - 2019-09-30

0.2.0 spans a pretty wide time period with [around 290 commits](https://github.com/wren-lang/wren/compare/0.1.0...main).
This includes many bug fixes, improvements, clarity in the
code and documentation and so on. There's too many to explicitly list.
Below is the obvious user facing stuff that was easy to spot in the history.

Most noteworthy is that 'relative imports' are a slightly breaking change,
but help pave the way forward toward a consistency for modules.

### Language/VM

- `import` was made smarter, differentiating relative from logical
- `Fiber` can now accept a value from the first `call`/`transfer`
- Added `String.trim`, `String.trimEnd`, `String.trimStart` variants
- Added `String.split`, `String.replace`, `String.fromByte`
- Added `String.indexOf(needle, startIndex)`
- Added `Sequence.take` and `Sequence.skip`
- Added `List.filled(count, value)`
- Added `Num.pow`, `Num.log`, `Num.round`
- Added `Num.largest`, `Num.smallest`
- Added `Map` iteration (`MapEntry`)

#### C API

- Added `wren.hpp` for use in c++
- Added void* user data to `WrenVM`
- Allow hosts with no module loader to still load optional modules.
- Added `wrenAbortFiber`

### CLI
Please note that beyond 0.2.0 the CLI will have it's own changelog.
This list is not exhaustive. For a fuller history see the commit log above.

- Add path module
- Add `--version`
- Add REPL written in Wren
- Add Stdin.isTerminal
- Added Platform class
- Rename `process` module to `os`

## [0.1.0] - 2016-05-21

First declared version. Everything is new!

[upstream]: https://github.com/wren-lang/wren
[base]: https://github.com/wren-lang/wren/commit/99d2f0b8fc2686134b32b18166e037639f7e9f2c
[unreleased]: https://github.com/GoldcrestLang/goldcrest/compare/0.5.0...main
[0.5.0]: https://github.com/GoldcrestLang/goldcrest/releases/tag/0.5.0
[0.4.0]: https://github.com/wren-lang/wren/releases/tag/0.4.0
[0.3.0]: https://github.com/wren-lang/wren/releases/tag/0.3.0
[0.2.0]: https://github.com/wren-lang/wren/releases/tag/0.2.0
[0.1.0]: https://github.com/wren-lang/wren/releases/tag/0.1.0
