^title

## Goldcrest is a small, fast, class-based concurrent scripting language

---

Think Smalltalk in a Lua-sized package with a dash of Erlang and wrapped up in
a familiar, modern [syntax][].

<pre class="snippet">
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
</pre>

 *  **Goldcrest is small.** The VM implementation is under [4,000
    semicolons][src]. You can skim the whole thing in an afternoon. It's *small*,
    but not *dense*. It is readable and [lovingly-commented][nan].

 *  **Goldcrest is fast.** A fast single-pass compiler to tight bytecode, and a
    compact object representation help Goldcrest [compete with other dynamic
    languages][perf].

 *  **Goldcrest is class-based.** There are lots of scripting languages out
    there, but many have unusual or non-existent object models. Goldcrest places
    [classes][] front and center.

 *  **Goldcrest is concurrent.** Lightweight [fibers][] are core to the
    execution model and let you organize your program into a flock of
    communicating coroutines.

 *  **Goldcrest is a scripting language.** Goldcrest is intended for embedding
    in applications. It has no dependencies, a small standard library,
    and [an easy-to-use API][embedding]. It is written in C++26.

---

Goldcrest is a fork of [Wren][], the language that all of this comes from. Scripts
for Wren mostly run on Goldcrest, but not the other way around.

If you like the sound of this, [let's get started][started].

[syntax]: syntax.html
[src]: https://github.com/wren-lang/wren/tree/main/src
[nan]: https://github.com/wren-lang/wren/blob/46c1ba92492e9257aba6418403161072d640cb29/src/wren_value.h#L378-L433
[perf]: performance.html
[classes]: classes.html
[fibers]: concurrency.html
[embedding]: embedding
[started]: getting-started.html
[wren]: https://wren.io
