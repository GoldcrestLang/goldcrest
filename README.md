<picture>
  <source media="(prefers-color-scheme: dark)" srcset="doc/site/static/goldcrest-dark.svg">
  <img src="doc/site/static/goldcrest.svg" alt="Goldcrest" width="240">
</picture>

## Goldcrest is a small, fast, class-based concurrent scripting language

Think Smalltalk in a Lua-sized package with a dash of Erlang and wrapped up in
a familiar, modern [syntax][]. Goldcrest grew out of [Wren](https://wren.io), and is
a [fork of it](#a-fork-of-wren).

```dart
System.print("Hello, world!")

class Goldcrest {
  flyTo(city) {
    System.print("Flying to %(city)")
  }
}

var adjectives = Fiber.new {
  ["small", "clean", "fast"].each {|word| Fiber.yield(word) }
}

while (!adjectives.isDone) System.print(adjectives.call())
```

 *  **Goldcrest is small.** The VM implementation is under [4,500
    semicolons][src]. You can skim the whole thing in an afternoon. It's *small*,
    but not *dense*. It is readable and [lovingly-commented][nan].

 *  **Goldcrest is fast.** It has a fast single-pass compiler to tight bytecode
    and a compact object representation, and runs Wren's benchmarks [about 1.5
    times as fast as Wren][perf].

 *  **Goldcrest is class-based.** There are lots of scripting languages out
    there, but many have unusual or non-existent object models. Goldcrest places
    [classes][] front and center.

 *  **Goldcrest is concurrent.** Lightweight [fibers][] are core to the
    execution model and let you organize your program into an army of
    communicating coroutines.

 *  **Goldcrest is a scripting language.** Goldcrest is intended for embedding
    in applications. It has no dependencies, a small standard library,
    and [an easy-to-use API][embedding]. This fork is C++26.

You can [try it in your browser][try], or read [the documentation][site].

## A fork of Wren

Goldcrest is a fork of [Wren](https://github.com/wren-lang/wren) 0.4.0, made for
[embedding][] in C++. It adds to the language, with `a += b`, `call(name: value)` and
`"%.2(price)"` among others, so it goes by another name: scripts for Wren mostly run
on Goldcrest, but not the other way around. [Coming from Wren][coming] tells what to
look out for, and [CHANGELOG.md](CHANGELOG.md) has the whole list.

The library is `src/`, with `src/include/goldcrest.hpp` as its API:

```cpp
double add(Counter& counter, double n) { return counter.total += n; }
constexpr goldcrest::Binding kCounter[] = {goldcrest::method<"add", add>()};

goldcrest::Options options;
options.host = &counter;
options.write = [](std::string_view text) { std::cout << text; };
options.bind("main", "Counter", kCounter);  // class Counter { foreign static add(n) }

goldcrest::Vm vm(options);
if (!vm.interpret("main", source)) return;

const goldcrest::Handle type = vm.variable("main", "Counter");
if (vm.call(type, vm.method("reaches(_)"), 10)) done = vm.answer<bool>();
```

Building it and running the test suite takes CMake 4, a C++26 compiler and
Python 3:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

[try]: https://goldcrestlang.github.io/goldcrest/try/
[site]: https://goldcrestlang.github.io/goldcrest/
[syntax]: doc/site/syntax.markdown
[src]: src
[nan]: src/vm/goldcrest_value.h
[perf]: doc/site/performance.markdown
[classes]: doc/site/classes.markdown
[fibers]: doc/site/concurrency.markdown
[embedding]: doc/site/embedding/index.markdown
[coming]: doc/site/coming-from-wren.markdown
