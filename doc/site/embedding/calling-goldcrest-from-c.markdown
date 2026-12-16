^title Calling Goldcrest from C++

From C++, we can tell Goldcrest to do stuff by calling `interpret()`, but that's
not always the ideal way to drive the VM. First of all, it's slow. It has to
parse and compile the string of source code you give it. Goldcrest has a pretty
fast compiler, but that's still a good bit of work.

It's also not an effective way to communicate. You can't pass arguments to
Goldcrest&mdash;at least, not without doing something nasty like converting them
to literals in a string of source code&mdash;and you can't get a result value
back.

`interpret()` is great for loading code into the VM, but it's not the best
way to execute code that's already been loaded. What we want to do is invoke
some already compiled chunk of code. Since Goldcrest is an object-oriented
language, "chunk of code" means a [method][], not a [function][].

[method]: ../method-calls.html
[function]: ../functions.html

The way to do this is `call()`:

<pre class="snippet" data-lang="cpp">
const goldcrest::Handle engine = vm.variable("main", "GameEngine");
const goldcrest::Handle update = vm.method("update(_)");

if (vm.call(engine, update, elapsedTime)) ...
</pre>

It needs a few things:

* **The receiver object to invoke the method on.** The receiver's class
  determines which method is actually called.

* **The method to call.** Goldcrest is dynamically typed, so this means we'll look
  it up by name. Further, since Goldcrest supports overloading by arity, we
  actually need its entire [signature][].

[signature]: ../method-calls.html#signature

* **The arguments to pass to the method.**

We'll tackle these one at a time.

## Getting a Method Handle

When you run a chunk of Goldcrest code like this:

<pre class="snippet">
object.someMethod(1, 2, 3)
</pre>

At runtime, the VM has to look up the class of `object` and find a method there
whose signature is `someMethod(_,_,_)`. This sounds like it's doing some string
manipulation&mdash;at the very least hashing the signature&mdash;every time a
method is called. That's how many dynamic languages work.

But, as you can imagine, that's pretty slow. So, instead, Goldcrest does as much
of that work at compile time as it can. When it's compiling the above code to
bytecode, it takes that method signature and converts it to a *method symbol*,
a number that uniquely identifes that method. That's the only part of the
process that requires treating a signature as a string.

At runtime, the VM just looks for the method *symbol* in the receiver's class's
method table. In fact, the way it's implemented today, the symbol is simply the
array index into the table. That's [why method calls are so fast][perf] in
Goldcrest.

[perf]: ../performance.html

It would be a shame if calling a method from C++ didn't have that same speed
benefit. To achieve that, we split the process of calling a method into two
steps. First, we create a handle that represents a "compiled" method signature:

<pre class="snippet" data-lang="cpp">
const goldcrest::Handle update = vm.method("update(_)");
</pre>

That takes a method signature as a string and gives you back an opaque handle
that represents the compiled method symbol. Now you have a *reusable* handle
that can be used to very quickly call a certain method given a receiver and some
arguments.

This is just a regular [handle][], which means you can hold onto it as long as
you like. Typically, you'd get it once outside of your application's performance
critical loops and reuse it as long as you need.

[handle]: slots-and-handles.html#handles

## Getting a Receiver

OK, we have a method, but who are we calling it on? We need a receiver. Any object
you have a handle to can be one.

Needing a receiver to call some Goldcrest code from C++ might feel strange if you
just want to invoke a bare *function* from Goldcrest. If you want to define some
executable operation that isn't logically tied to a specific object, the natural way
is to define a static method on an appropriate class.

For example, say we're making a game engine. From C++, we want to tell the game
engine to update all of the entities each frame. We'll keep track of the list of
entities within Goldcrest, so from C++, there's no obvious object to call
`update(_)` on. Instead, we'll just make it a static method:

<pre class="snippet">
class GameEngine {
  static update(elapsedTime) {
    // ...
  }
}
</pre>

Often, when you call a Goldcrest method from C++, you'll be calling a static
method. But, even then, you need a receiver. Now, though, the receiver is the
*class itself*. Classes are first class objects in Goldcrest, and when you define
a named class, you're really declaring a variable with the class's name and
storing a reference to the class object in it.

Assuming you declared that class at the top level of the module "main", this gives
you a handle to it:

<pre class="snippet" data-lang="cpp">
const goldcrest::Handle engine = vm.variable("main", "GameEngine");
</pre>

We could do this every time we call `update()`, but, again, that's kind of slow
because we're looking up "GameEngine" by name each time. A faster solution is to
create a handle to the class once and use it each time.

## Passing Arguments

The arguments come after the method, one for each of its parameters. They can be
of any of the types that a [slot can be set to][slots]: numbers, strings,
`nullptr`, ranges, other handles.

[slots]: slots-and-handles.html#writing-slots

`call()` returns a `goldcrest::Result` like `interpret()` to tell you if the
method completed successfully or a runtime error occurred. (It never returns
`Failure::Compile` since it doesn't compile anything.) It keeps running until
either the method returns or a fiber [suspends][].

[suspends]: ../modules/core/fiber.html#fiber.suspend()

## Getting the Return Value

After a call that worked, `answer()` gives what the method returned, if it is of
the type that you ask for:

<pre class="snippet" data-lang="cpp">
if (vm.call(engine, score))
{
  if (const auto points = vm.answer&lt;int>()) show(*points);
}
</pre>

A string that it returns is good until the next call. If you don't need the return
value, you can ignore it.

## Setting the Slots Yourself

All of this goes through the slot array. **The receiver for a method call goes in
slot zero**, the arguments are in consecutive slots after it, and the return value
is in slot zero afterwards. If you want to set these yourself, say to pass a map,
there is a `call()` that takes only the method:

<pre class="snippet" data-lang="cpp">
vm.ensureSlots(4);
vm.set(0, engine);
vm.setNewMap(1);
vm.set(2, "width");
vm.set(3, 400);
vm.setMapValue(1, 2, 3);
if (vm.call(resize)) ...
</pre>

Slots that are left over after the arguments, like the last two here, do no harm.

This is how you drive Goldcrest from C++, but how do you put control in Goldcrest's
hands? For that, you'll need the next section...

<a class="right" href="calling-c-from-goldcrest.html">Calling C++ From Goldcrest &rarr;</a>
<a href="slots-and-handles.html">&larr; Slots and Handles</a>
