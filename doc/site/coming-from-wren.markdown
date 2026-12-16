^title Coming from Wren

Goldcrest is a fork of [Wren][]. Your scripts will most likely just work, and the
code that embeds the VM needs some rewriting, because the API is C++ now. This page
goes through both.

[wren]: https://wren.io

## Scripts

Scripts for Goldcrest end in `.crest`. The VM itself never sees a file name, so it is
up to your [module loader][load] whether it goes on looking for `.wren`.

[load]: embedding/configuring-the-vm.html#load

Of the 886 scripts that Wren tests itself with, leaving out the benchmarks, 881 do
exactly the same on Goldcrest. One of the others needs a program around it that
knows its name, and the other four are in this list of what may be different:

 *  **Maps have an order.** They are iterated over in the order their keys were added.
    Wren's order was arbitrary, so no script should have relied on it. What
    `iterate()` of a map returns is a number with another meaning, too.

 *  **`List.sort()` is stable.** Elements that are equal stay in the order they were.

 *  **Zero bytes are printed.** `System.print("a\0b")` used to stop at the zero.

 *  **Endless recursion ends.** More than 65536 calls in a fiber are the runtime error
    "Stack overflow." Wren goes on until there is no memory left.

 *  **Errors say more.** "List does not implement 'cout'. Did you mean 'count'?" Only
    a script that compares the text of `Fiber.error` notices.

 *  **Line ends in strings are always `\n`**, even when the file has those of Windows.

 *  **Bitwise operators** give the same result on every processor for negative numbers
    and for shifts by 32 or more, where Wren's depend on it.

A few things that used to go wrong silently are errors now, such as functions that
close over more than 256 variables, and code nested more than 512 levels deep. The
[changelog](changelog.html) has all of them.

## What is new in the language

Once your scripts run, these make them shorter:

<pre class="snippet">
var total = 10
total += 5                        // Also -=, *=, /= and the others.
System.print("%.2(total / 4)")    //> 3.75

class Window {
  static open(title, options) {
    System.print("%(title): %(options["width"])")
  }
}
Window.open("Help", width: 400)   //> Help: 400
</pre>

There is more about them in [assignment][], [formats][] and [named arguments][].

[assignment]: variables.html#assignment
[formats]: values.html#interpolation
[named arguments]: method-calls.html

## The host

There is no C API any more: what includes `goldcrest.hpp` has to be C++26.
Everything is in the namespace `goldcrest`, and what used to be a function with a
`WrenVM*` is a member of `goldcrest::Vm`.

This is a small host for Wren:

<pre class="snippet" data-lang="c">
static void writeText(WrenVM* vm, const char* text)
{
  printf("%s", text);
}

WrenConfiguration config;
wrenInitConfiguration(&amp;config);
config.writeFn = writeText;
WrenVM* vm = wrenNewVM(&amp;config);

wrenInterpret(vm, "main", source);

wrenEnsureSlots(vm, 2);
wrenGetVariable(vm, "main", "Game", 0);
WrenHandle* game = wrenGetSlotHandle(vm, 0);
WrenHandle* update = wrenMakeCallHandle(vm, "update(_)");

wrenSetSlotHandle(vm, 0, game);
wrenSetSlotDouble(vm, 1, 0.16);
wrenCall(vm, update);

wrenReleaseHandle(vm, update);
wrenReleaseHandle(vm, game);
wrenFreeVM(vm);
</pre>

And this is the same one for Goldcrest:

<pre class="snippet" data-lang="cpp">
goldcrest::Options options;
options.write = [](std::string_view text) { std::cout &lt;&lt; text; };
goldcrest::Vm vm(options);

if (!vm.interpret("main", source)) return;

const goldcrest::Handle game = vm.variable("main", "Game");
const goldcrest::Handle update = vm.method("update(_)");
if (!vm.call(game, update, 0.16)) return;
</pre>

The VM and the handles free themselves. `interpret()` and `call()` return a `Result`,
and the compiler warns you if you ignore it.

### What became of what

Most functions only lost their prefix: `wrenInsertInList()` is `vm.insertInList()`,
with the same parameters in the same order. These are the ones that changed:

<table class="names">
  <tr><th>Wren</th><th>Goldcrest</th></tr>
  <tr><td><code>wrenNewVM()</code>, <code>wrenFreeVM()</code></td><td>the constructor and the destructor of <code>Vm</code></td></tr>
  <tr><td><code>wrenMakeCallHandle()</code></td><td><code>vm.method()</code></td></tr>
  <tr><td><code>wrenReleaseHandle()</code></td><td>a <code>Handle</code> does it itself</td></tr>
  <tr><td><code>wrenGetSlotDouble()</code>, <code>...Bool()</code>, <code>...String()</code>, <code>...Bytes()</code>, <code>...Handle()</code></td><td><code>vm.get&lt;T>()</code></td></tr>
  <tr><td><code>wrenSetSlotDouble()</code> and so on, <code>wrenSetSlotNull()</code></td><td><code>vm.set()</code></td></tr>
  <tr><td><code>wrenSetSlotNewList()</code>, <code>...NewMap()</code>, <code>...NewForeign()</code></td><td><code>vm.setNewList()</code>, <code>vm.setNewMap()</code>, <code>vm.setNewForeign()</code> or <code>vm.emplace&lt;T>()</code></td></tr>
  <tr><td><code>wrenGetSlotType()</code>, <code>wrenGetSlotCount()</code></td><td><code>vm.type()</code>, or <code>vm.holds&lt;T>()</code>; <code>vm.slotCount()</code></td></tr>
  <tr><td><code>wrenGetSlotForeign()</code></td><td><code>vm.foreign&lt;T>()</code></td></tr>
  <tr><td><code>wrenGetListCount()</code>, <code>wrenGetMapCount()</code>, <code>wrenGetMapContainsKey()</code></td><td><code>vm.listCount()</code>, <code>vm.mapCount()</code>, <code>vm.mapContainsKey()</code></td></tr>
  <tr><td><code>wrenGetUserData()</code></td><td><code>vm.host&lt;T>()</code></td></tr>
  <tr><td><code>wrenSetUserData()</code></td><td>none: it is set once, in the options</td></tr>
  <tr><td><code>wrenGetVersionNumber()</code></td><td><code>GOLDCREST_VERSION_NUMBER</code></td></tr>
</table>

And these are the members of `WrenConfiguration`:

<table class="names">
  <tr><th>Wren</th><th>Goldcrest</th></tr>
  <tr><td><code>writeFn</code>, <code>errorFn</code></td><td><code>write</code>, and <code>error</code> with a single <code>Error</code></td></tr>
  <tr><td><code>loadModuleFn</code></td><td><code>load</code>, which returns the source as a string; there is nothing to free, so no <code>onComplete</code></td></tr>
  <tr><td><code>resolveModuleFn</code></td><td><code>resolve</code></td></tr>
  <tr><td><code>bindForeignMethodFn</code></td><td><code>bind()</code>, or <code>foreignMethod</code></td></tr>
  <tr><td><code>bindForeignClassFn</code></td><td><code>foreignClass</code></td></tr>
  <tr><td><code>reallocateFn</code></td><td><code>reallocate</code></td></tr>
  <tr><td><code>userData</code></td><td><code>host</code></td></tr>
</table>

The callbacks are no longer given the VM. They are `std::function`s, so a lambda can
capture what it needs. Foreign methods still are, as a reference.

Macros that began with `WREN_` begin with `GOLDCREST_`, like
`GOLDCREST_OPT_RANDOM`.

### Foreign methods

They can stay as they are, with the names changed. But a static one that takes numbers,
strings and the like doesn't have to bother with slots any more. A plain C++ function
will do, and the types of the arguments are checked for you:

<pre class="snippet" data-lang="cpp">
double add(double a, double b) { return a + b; }
constexpr goldcrest::Binding kMath[] = {
    goldcrest::method&lt;"add", add>(),
};

options.bind("main", "Math", kMath);
</pre>

[Calling C++ from Goldcrest][calling] has the details.

[calling]: embedding/calling-c-from-goldcrest.html

### The build

The makefiles, the projects for Visual Studio and Xcode, and the script that made a
single file of it all are gone. Use [CMake][building], or compile the files in
`src/vm` and `src/optional` along with yours.

[building]: getting-started.html#building-goldcrest

## What stayed with Wren

The command-line tool is a [project of its own][cli], with modules for files, processes
and timers. It runs Wren, and there is none for Goldcrest. To play with the language,
there is a [page that runs it in the browser](try).

[cli]: https://wren.io/cli
