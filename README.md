## Wren is a small, fast, class-based concurrent scripting language

Think Smalltalk in a Lua-sized package with a dash of Erlang and wrapped up in
a familiar, modern [syntax][].

```dart
System.print("Hello, world!")

class Wren {
  flyTo(city) {
    System.print("Flying to %(city)")
  }
}

var adjectives = Fiber.new {
  ["small", "clean", "fast"].each {|word| Fiber.yield(word) }
}

while (!adjectives.isDone) System.print(adjectives.call())
```

 *  **Wren is small.** The VM implementation is under [4,000 semicolons][src].
    You can skim the whole thing in an afternoon. It's *small*, but not
    *dense*. It is readable and [lovingly-commented][nan].

 *  **Wren is fast.** A fast single-pass compiler to tight bytecode, and a
    compact object representation help Wren [compete with other dynamic
    languages][perf].

 *  **Wren is class-based.** There are lots of scripting languages out there,
    but many have unusual or non-existent object models. Wren places
    [classes][] front and center.

 *  **Wren is concurrent.** Lightweight [fibers][] are core to the execution
    model and let you organize your program into an army of communicating
    coroutines.

 *  **Wren is a scripting language.** Wren is intended for embedding in
    applications. It has no dependencies, a small standard library,
    and [an easy-to-use API][embedding]. This fork is C++26.

## This fork

A fork of [wren-lang/wren](https://github.com/wren-lang/wren) 0.4.0, made for
[embedding](http://wren.io/embedding/) in C++. The language is the same, with
`a += b` and `call(name: value)` added; [CHANGELOG.md](CHANGELOG.md) has the list.
The library is `src/`, with `src/include/wren.hpp` as its API:

```cpp
double add(Counter& counter, double n) { return counter.total += n; }
constexpr wren::Binding kCounter[] = {wren::method<"add", add>()};

wren::Options options;
options.host = &counter;
options.write = [](std::string_view text) { std::cout << text; };
options.bind("main", "Counter", kCounter);  // class Counter { foreign static add(n) }

wren::Vm vm(options);
if (!vm.interpret("main", source)) return;

const wren::Handle type = vm.variable("main", "Counter");
if (vm.call(type, vm.method("reaches(_)"), 10)) done = vm.answer<bool>();
```

Building it and running the test suite takes CMake 4, a C++26 compiler and
Python 3:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

[syntax]: http://wren.io/syntax.html
[src]: https://github.com/wren-lang/wren/tree/main/src
[nan]: https://github.com/wren-lang/wren/blob/93dac9132773c5bc0bbe92df5ccbff14da9d25a6/src/vm/wren_value.h#L486-L541
[perf]: http://wren.io/performance.html
[classes]: http://wren.io/classes.html
[fibers]: http://wren.io/concurrency.html
[embedding]: http://wren.io/embedding/
