^title Calling C++ from Goldcrest

When we are ensconced within the world of Goldcrest, the external C++ world is
"foreign" to us. There are two reasons we might want to bring some foreign
flavor into our VM:

* We want to execute code written in C++.
* We want to store raw C++ data.

Since Goldcrest is object-oriented, behavior lives in methods, so for the former
we have **foreign methods**. Likewise, data lives in objects, so for the latter,
we define **foreign classes**. This page is about the first, foreign methods. The
[next page][] covers foreign classes.

[next page]: storing-c-data.html

A foreign method looks to Goldcrest like a regular method. It is defined on a
Goldcrest class, it has a name and signature, and calls to it are dynamically
dispatched. The only difference is that the *body* of the method is written in C++.

A foreign method is declared in Goldcrest like so:

<pre class="snippet">
class Math {
  foreign static add(a, b)
  foreign static pi
}
</pre>

The `foreign` keyword tells Goldcrest that the method `add()` is declared on
`Math`, but implemented in C++. Both static and instance methods can be foreign.

## Binding Functions

For static methods, a C++ function is all you need. `goldcrest::method` makes it
a method with the name you give it, and `goldcrest::getter` a getter:

<pre class="snippet" data-lang="cpp">
double add(double a, double b) { return a + b; }
double pi() { return std::numbers::pi; }

constexpr goldcrest::Binding kMath[] = {
    goldcrest::method&lt;"add", add>(),
    goldcrest::getter&lt;"pi", pi>(),
};
</pre>

When you [configure the VM][config], you say which module and class these are for:

<pre class="snippet" data-lang="cpp">
goldcrest::Options options;
options.bind("main", "Math", kMath);
goldcrest::Vm vm(options);
</pre>

[config]: configuring-the-vm.html

The VM looks them up when a class that declares a foreign method is executed --
when the `class` statement itself is evaluated. It does this *once* and associates
the function with that method. This way, *calls* to the foreign method are fast.

### Arguments and answers

How many arguments the method takes and of which types comes from the function.
They can be numbers, bools, `std::string_view`, a `goldcrest::List`, or a
`goldcrest::Handle` for a value of any type, and a `std::optional` of those where
null is allowed. If a script passes something else, the function isn't called and
the script gets a runtime error:

    add: argument 2 must be a number

What the function returns goes back to Goldcrest: a number, a bool, a string, a
range as a list, or null if it is `void`.

### Errors

If a function can fail, let it return a `std::expected` with a string as the
error. The error becomes a runtime error in Goldcrest, which a script can handle
like any other:

<pre class="snippet" data-lang="cpp">
std::expected&lt;double, std::string> root(double n)
{
  if (n &lt; 0.0) return std::unexpected("No root of a negative number.");
  return std::sqrt(n);
}
</pre>

An exception the function throws does the same.

If the error is about a name that the script got wrong, `goldcrest::nearest()` finds
the one it probably meant, or returns an empty string if none is similar. The errors
of the VM use it for their "Did you mean":

<pre class="snippet" data-lang="cpp">
constexpr std::array&lt;std::string_view, 3> kDrinks = {"tea", "coffee", "water"};

const std::string_view meant = goldcrest::nearest("cofee", kDrinks);  // "coffee"
</pre>

### State

A function usually wants to do something to your program, so it can take the
program's own object as its first parameter, by reference:

<pre class="snippet" data-lang="cpp">
void spawn(Game& game, std::string_view kind) { game.spawn(kind); }

constexpr goldcrest::Binding kGame[] = {goldcrest::method&lt;"spawn", spawn>()};

Game game;
goldcrest::Options options;
options.host = &game;
options.bind("main", "Game", kGame);
</pre>

It is the one that `options.host` points to, and has to be of that very type.

## Implementing a Foreign Method by Hand

For methods of instances, and for maps and foreign objects as arguments, you write
a function that works with the [slot array][] itself. These all have the same
signature:

[slot array]: slots-and-handles.html

<pre class="snippet" data-lang="cpp">
void mathAdd(goldcrest::Vm& vm)
{
  const double a = vm.get&lt;double>(1);
  const double b = vm.get&lt;double>(2);
  vm.set(0, a + b);
}
</pre>

When a foreign method is called from Goldcrest, the VM sets up the slot array with
the receiver and arguments to the call. As in calling Goldcrest from C++, the
receiver object is in slot zero, and arguments are in consecutive slots after that.
If you want the foreign method to return a value, place it in slot zero.

Nothing checks the types of the arguments here. Ask `vm.holds<double>(1)` if you
don't trust the script, and end the method with a runtime error if you don't like
the answer:

<pre class="snippet" data-lang="cpp">
if (!vm.holds&lt;double>(1)) return vm.abortFiber("Expected a number.");
</pre>

A static method written like this can be in the same table as the others, with its
signature: `{"add(_,_)", mathAdd}`. For the methods of instances, the VM asks a
function in the options which one to use:

<pre class="snippet" data-lang="cpp">
options.foreignMethod = [](std::string_view module, std::string_view className,
                           bool isStatic, std::string_view signature)
    -> goldcrest::ForeignMethod
{
  if (className == "Vector" && !isStatic)
  {
    if (signature == "length") return vectorLength;
    if (signature == "scale(_)") return vectorScale;
  }
  return nullptr;
};
</pre>

It is passed the module containing the class declaration, the name of the class
containing the method, whether or not it's a static method, and the method's
signature. What was bound with `bind()` is not asked for here.

To find out where in the script it was called, for a log say, a foreign method can go
through `vm.frames()`. These are the calls in progress in the current fiber, the
innermost first, each with its module, function and line:

<pre class="snippet" data-lang="cpp">
void logWhere(goldcrest::Vm& vm)
{
  for (const goldcrest::Frame& frame : vm.frames())
  {
    std::cout &lt;&lt; frame.module &lt;&lt; ":" &lt;&lt; frame.line &lt;&lt; " in " &lt;&lt; frame.function &lt;&lt; "\n";
  }
}
</pre>

Calls inside the core library, like that of `each()`, are left out. The names are
only good until the method returns.

While your foreign method is executing, the VM is completely suspended. No other
fibers run until your foreign method returns. You should *not* try to resume the
VM from within a foreign method by calling `call()` or `interpret()`. The VM is not
re-entrant.

This covers foreign behavior, but what about foreign *state*? For that, we need
a foreign *class*...

<a class="right" href="storing-c-data.html">Storing C++ Data &rarr;</a>
<a href="calling-goldcrest-from-c.html">&larr; Calling Goldcrest from C++</a>
