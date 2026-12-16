^title Performance

Even though most benchmarks aren't worth the pixels they're printed on, people
seem to like them, so here are a few. They compare Goldcrest with [Wren][], the
language it is a fork of, on Wren's own benchmarks:

[wren]: https://wren.io

<table class="chart">
  <tr>
    <th>map_numeric</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.324s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 35%;">Goldcrest 0.114s&nbsp;</div>
    </td>
    <td class="ratio">2.8&times;</td>
  </tr>
  <tr>
    <th>fib</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.116s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 57%;">Goldcrest 0.066s&nbsp;</div>
    </td>
    <td class="ratio">1.8&times;</td>
  </tr>
  <tr>
    <th>map_string</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.031s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 58%;">Goldcrest 0.018s&nbsp;</div>
    </td>
    <td class="ratio">1.7&times;</td>
  </tr>
  <tr>
    <th>fibers</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.027s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 59%;">Goldcrest 0.016s&nbsp;</div>
    </td>
    <td class="ratio">1.7&times;</td>
  </tr>
  <tr>
    <th>binary_trees</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.103s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 63%;">Goldcrest 0.065s&nbsp;</div>
    </td>
    <td class="ratio">1.6&times;</td>
  </tr>
  <tr>
    <th>binary_trees_gc</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.329s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 72%;">Goldcrest 0.238s&nbsp;</div>
    </td>
    <td class="ratio">1.4&times;</td>
  </tr>
  <tr>
    <th>api_foreign_method</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.137s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 74%;">Goldcrest 0.101s&nbsp;</div>
    </td>
    <td class="ratio">1.4&times;</td>
  </tr>
  <tr>
    <th>api_call</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.023s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 74%;">Goldcrest 0.017s&nbsp;</div>
    </td>
    <td class="ratio">1.4&times;</td>
  </tr>
  <tr>
    <th>for</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.033s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 76%;">Goldcrest 0.025s&nbsp;</div>
    </td>
    <td class="ratio">1.3&times;</td>
  </tr>
  <tr>
    <th>string_equals</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.084s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 80%;">Goldcrest 0.067s&nbsp;</div>
    </td>
    <td class="ratio">1.3&times;</td>
  </tr>
  <tr>
    <th>delta_blue</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.061s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 84%;">Goldcrest 0.051s&nbsp;</div>
    </td>
    <td class="ratio">1.2&times;</td>
  </tr>
  <tr>
    <th>method_call</th>
    <td>
      <div class="chart-bar" style="width: 100%;">Wren 0.051s&nbsp;</div>
      <div class="chart-bar goldcrest" style="width: 86%;">Goldcrest 0.044s&nbsp;</div>
    </td>
    <td class="ratio">1.2&times;</td>
  </tr>
</table>

**Shorter bars are better.** Each pair of bars has a scale of its own, where Wren
is the full width, and the number on the right tells how many times faster
Goldcrest is. The geometric mean of them all is 1.5.

Each benchmark is run 15 times, the two languages taking turns on the same core,
and the best time is kept. It only measures the time taken to execute the
benchmarked code itself, not interpreter startup. The shortest ones take about
0.02 seconds, so their last digit is mostly noise.

These were run in December 2026 on an AMD Ryzen 9 9950X3D with Windows 11. Both
virtual machines were built with Clang 23.1.7 and `-O3`. Wren is its main branch,
which calls itself 0.4.0.

Programs with many objects or large maps also take less memory, `map_numeric` 80 MB
instead of 102. The smallest take about 1 MB more, 6.6 MB instead of 5.4.

The programs are in `test/benchmark`, and Wren's are
[here](https://github.com/wren-lang/wren/tree/main/test/benchmark). They do not
cover everything: none of them sorts a list or searches a string, for example.

## Why is Goldcrest fast?

Languages come in four rough performance buckets, from slowest to fastest:

1.  Tree-walk interpreters: Ruby 1.8.7 and earlier, Io, that
    interpreter you wrote for a class in college.

2.  Bytecode interpreters: CPython,
    Ruby 1.9 and later, Lua, early JavaScript VMs.

3.  JIT compiled dynamically typed languages: Modern JavaScript VMs,
    LuaJIT, PyPy, some Lisp/Scheme implementations.

4.  Statically typed languages: C, C++, Java, C#, Haskell, etc.

Most languages in the first bucket aren't suitable for production use. (Servers
are one exception, because you can throw more hardware at a slow language
there.) Languages in the second bucket are fast enough for many use cases, even
on client hardware, as the success of the listed languages shows. Languages in
the third bucket are quite fast, but their implementations are breathtakingly
complex, often rivaling that of compilers for statically-typed languages.

Goldcrest is in the second bucket. If you want a simple implementation that's fast
enough for real use, this is the sweet spot. In addition, Goldcrest has a few
tricks up its sleeve:

### A compact value representation

A core piece of a dynamic language implementation is the data structure used
for variables. It needs to be able to store (or reference) a value of any type,
while also being as compact as possible. Goldcrest uses a technique called *[NaN
tagging][]* for this.

[nan tagging]: http://wingolog.org/archives/2011/05/18/value-representation-in-javascript-implementations

All values are stored internally in Goldcrest as small, eight-byte
double-precision floats. Since that is also Goldcrest's number type, in order to
do arithmetic, no conversion is needed before the "raw" number can be accessed: a
value holding a number *is* a valid double. This keeps arithmetic fast.

To store values of other types, it turns out there's a ton of unused bits in a
NaN double. You can stuff a pointer for heap-allocated objects, with room left
over for special values like `true`, `false`, and `null`. This means numbers,
bools, and null are unboxed. It also means an entire value is only eight bytes,
the native word size on 64-bit machines. Smaller = faster when you take into
account CPU caching and the cost of passing values around.

### Fixed object layout

Most dynamic languages treat objects as loose bags of named properties. You can
freely add and remove properties from an object after you've created it.
Languages like Lua and JavaScript don't even have a well-defined concept of a
"type" of object.

Goldcrest is strictly class-based. Every object is an instance of a class.
Classes in turn have a well-defined declarative syntax, and cannot be
imperatively modified. In addition, fields in Goldcrest are private to the
class&mdash;they can only be accessed from methods defined directly on that
class.

Put all of that together and it means you can determine at *compile* time
exactly how many fields an object has and what they are. In other languages,
when you create an object, you allocate some initial memory for it, but that
may have to be reallocated multiple times as fields are added and the object
grows. Goldcrest just does a single allocation up front for exactly the right
number of fields.

Likewise, when you access a field in other languages, the interpreter has to
look it up by name in a hash table in the object, and then maybe walk its
inheritance chain if it can't find it. It must do this every time since fields
may be added freely. In Goldcrest, field access is just accessing a slot in the
instance by an offset known at compile time: it's just adding a few pointers.

### Copy-down inheritance

When you call a method on an object, the method must be located. It could be
defined directly on the object's class, or it may be inheriting it from some
superclass. This means that in the worst case, you may have to walk the
inheritance chain to find it.

Advanced implementations do very smart things to optimize this, but it's made
more difficult by the mutable nature of the underlying language: if you can add
new methods to existing classes freely or change the inheritance hierarchy, the
lookup for a given method may actually change over time. You have to check for
that which costs CPU cycles.

Goldcrest's inheritance hierarchy is static and fixed at class definition time.
This means that we can copy down all inherited methods in the subclass when it's
created since we know those will never change. Method dispatch then just
requires locating the method in the class of the receiver.

### Method signatures

Goldcrest supports overloading by arity using its concept of [signatures]. This
makes the language more expressive, but also faster. When a method is called, we
look it up on the receiver's class. If we succeed in finding it, we also know it
has the right number of parameters.

This lets Goldcrest avoid the extra checking most languages need to do at runtime
to handle too few or too many arguments being passed to a method. In Goldcrest,
it's not *syntactically* possible to call a method with the wrong number of
arguments.

[signatures]: method-calls.html#signature

### Computed gotos

On compilers that support it, Goldcrest's core bytecode interpreter loop uses
something called [*computed gotos*][goto]. The hot core of a bytecode
interpreter is effectively a giant `switch` on the instruction being executed.

[goto]: http://eli.thegreenplace.net/2012/07/12/computed-goto-for-efficient-dispatch-tables/

Doing that using an actual `switch` confounds the CPU's [branch
predictor][]&mdash;there is basically a single branch point for the entire
interpreter. That quickly saturates the predictor and it just gets confused and
fails to predict anything, which leads to more CPU stalls and pipeline flushes.

[branch predictor]: http://en.wikipedia.org/wiki/Branch_predictor

Using computed gotos gives you a separate branch point at the end of each
instruction. Each gets its own branch prediction, which often succeeds since
some instruction pairs are more common than others. In my rough testing, this
makes a 5-10% performance difference.

### A single-pass compiler

Compile time is a relatively small component of a language's performance: code
only has to be compiled once but a given line of code may be run many times.
However, fast compilation helps with *startup* speed&mdash;the time it takes to
get anything up and running. For that, Goldcrest's compiler is quite fast.

It's modeled after Lua's compiler. Instead of tokenizing and then parsing to
create a bunch of AST structures which are then consumed and deallocated by
later phases, it emits code directly during parsing. This means it does minimal
memory allocation during a parse and has very little overhead.

## Why don't other languages do this?

Most of Goldcrest's performance comes from language design decisions. While it's
dynamically *typed* and *dispatched*, classes are relatively statically
*defined*. That makes a lot of things much easier. Other languages have a much
more mutable object model, and cannot change that without breaking lots of
existing code.

Goldcrest's closest sibling, by far, is Lua. Lua is more dynamic than Goldcrest
which makes its job harder. Lua also tries very hard to be compatible across a
wide range of hardware and compilers. If you have a C89 compiler for it, odds are
very good that you can run Lua on it.

Goldcrest asks for more: a compiler that knows C++26, and IEEE double precision
floats. That excludes older compilers and some edge case hardware, but makes things
like NaN tagging, computed gotos, and some other tricks possible.

<script src="script.js"></script>
