^title Slots and Handles

With `interpret()`, we can execute code, but that code can't do anything
particularly interesting. By default, the VM is isolated from the rest of the
world, so pretty much all it can do is turn your laptop into a lap warmer.

To make our Wren code *useful*, the VM needs to communicate with the outside
world. Wren uses a single unified set of functions for passing data into and out
of the VM. These functions are based on two fundamental concepts: **slots** and
**handles**.

You can get far without slots: [`call()`][call] passes arguments to a Wren method
for you, and [`wren::method`][method] makes a C++ function callable from Wren.
Both are made of what is on this page.

[call]: calling-wren-from-c.html
[method]: calling-c-from-wren.html

## The Slot Array

When you want to send data to Wren, read data from it, or generally monkey
around with Wren objects from C++, you do so by going through an array of slots.
Think of it as a shared message board that both the VM and your code leave notes
on for the other side to process.

The array is zero-based, and each slot can hold a value of any type. It is
dynamically sized, but it's your responsibility to ensure there are enough slots
*before* you use them. You do this by calling:

<pre class="snippet" data-lang="cpp">
vm.ensureSlots(4);
// Can now use slots 0 through 3, inclusive.
</pre>

This grows the slot array if needed to ensure that many slots are available. If
it's already big enough, this does nothing. You'll typically call this once
before populating the slots with data that you want to send to Wren.

After you ensure an array of slots, you can only rely on them being there until
you pass control back to Wren. That includes calling `call()` or `interpret()`,
or returning from a [foreign method][].

[foreign method]: calling-c-from-wren.html

If you read or write from a slot that you haven't ensured is valid, Wren makes
no guarantees about what will happen. I've heard rumors of smoke and feathers
flying out of a user's computer.

If you want to see how big the slot array is, use `vm.slotCount()`. Note that this
may be higher than the size you've ensured. Wren reuses the memory for this array
when possible, so you may get one bigger than you need if it happened to be laying
around.

When Wren [calls your C++ code][] and passes data to you, it ensures there are
enough slots for the objects it is sending you.

[calls your c++ code]: calling-c-from-wren.html

### Writing slots

Once you have some slots, you store data in them with `set()`:

<pre class="snippet" data-lang="cpp">
vm.set(0, true);
vm.set(1, 3.5);
vm.set(2, "some text");
vm.set(3, nullptr); // null
</pre>

It takes a C++ value and converts it to the corresponding [Wren value][]. All
kinds of C++ numbers become doubles, as that is what Wren's [native number
type][] is.

[wren value]: ../values.html
[native number type]: ../values.html#numbers

A string is copied into a new [String][] object managed by Wren's garbage
collector, so you can free your copy of it after you call this. It can be anything
that converts to a `std::string_view`. Since Wren strings may contain arbitrary
byte values, including the null byte, a view of a given length lets you pass those
in.

[string]: ../values.html#strings

Two more kinds of values are made of those: a `std::optional`, where none is null,
and any range, which becomes a list. The elements of the list pass through the
slots after the one you set.

<pre class="snippet" data-lang="cpp">
vm.set(0, std::vector{1, 2, 3});
</pre>

### Reading slots

You can, of course, also pull data out of slots:

<pre class="snippet" data-lang="cpp">
const bool flag = vm.get&lt;bool>(0);
const double number = vm.get&lt;double>(1);
const int whole = vm.get&lt;int>(1);
const std::string_view text = vm.get&lt;std::string_view>(2);
</pre>

These take a Wren value of the corresponding type and convert it to C++. An
integer type drops the fraction of a number.

A string is a view of the bytes managed by Wren. You should not hold on to it for
long. Wren does not promise that it won't move or free the data.

With `get()`, you are going from dynamically typed Wren data to statically typed
C++. It's up to *you* to ensure that you read a value as the correct type. If you
read a number from a slot that currently holds a string, you're gonna have a bad
time.

Fortunately, you often know what type of data you have in a slot. If not, you can
ask whether it can be read as the type you want:

<pre class="snippet" data-lang="cpp">
if (vm.holds&lt;int>(1)) ...
</pre>

For a number this also makes sure that it is not NaN and that the type has room
for it. An optional type is held by null, too.

There is also `type()`, which returns a `wren::Type` that says what type of value
is in the slot. It only covers the values that are supported by the API. Things
like ranges and instances of classes come back as `Type::Unknown`. If you want to
move that kind of data between Wren and C++, you'll have to pull the object apart
into simple primitive values first or use a [foreign class][].

[foreign class]: storing-c-data.html

### Looking up variables

There are a few other utility functions that move data into and out of slots.
Here's the first:

<pre class="snippet" data-lang="cpp">
vm.getVariable("main", "GameEngine", 0);
</pre>

This looks up a top level variable with the given name in the module with the
given name and stores its value in the given slot. Note that classes are just
objects stored in variables too, so you can use this to look up a class by its
name. Handy for calling static methods on it.

The variable has to be there. If you aren't sure, ask `hasModule()` and then
`hasVariable()`.

Like any method that works with strings, this one is a bit slow. It has to hash
the name and look it up in the module's string table. You might want to avoid
calling this in the middle of a hot loop where performance is critical. Instead,
it's faster to look up the variable once outside the loop and store a reference
to the object using a [handle](#handles). `vm.variable("main", "GameEngine")`
gives you one, without the need for a slot.

### Working with lists

The slot array is fine for moving a fixed number of objects between Wren and
C++, but sometimes you need to shuttle a larger or dynamically-sized ball of
stuff. [List objects][lists] work well for that.

[lists]: ../lists.html

To send one, `set()` the slot to a range. To read one, get a `wren::List`:

<pre class="snippet" data-lang="cpp">
const auto list = vm.get&lt;wren::List>(1);
for (int i = 0; i &lt; list.size(); i++)
{
  if (const auto number = list.at&lt;double>(i)) total += *number;
}
</pre>

`at()` gives an element if it is of the type that you ask for, or nothing.

You can also work with a list in a slot an element at a time. Create a new empty
list, or take one that Wren gave you, and add elements to it:

<pre class="snippet" data-lang="cpp">
vm.ensureSlots(2);
vm.setNewList(0);
vm.set(1, "element");
vm.insertInList(0, -1, 1);
</pre>

That's a lot of int parameters. They are:

* The slot where the list object is stored. That's the list you'll be modifying.

* The index within the list where you want to insert the element. Just like from
  within Wren, you can use a negative number to count back from the end, so `-1`
  appends to the list.

* The slot where the value you want to insert in the list can be found.

This means getting a value from C++ into a list is a two step operation. First
you move the value into a slot, then you take it from the slot and insert it in
the list. `listCount()`, `getListElement()` and `setListElement()` work the same
way.

### Working with maps

[Maps][] are like that, too. `setNewMap()` creates one, and the key is in a slot
just like the value:

<pre class="snippet" data-lang="cpp">
vm.ensureSlots(3);
vm.setNewMap(0);
vm.set(1, "width");
vm.set(2, 400);
vm.setMapValue(0, 1, 2);
</pre>

There are also `getMapValue()`, `mapContainsKey()`, `removeMapValue()` and
`mapCount()`.

[maps]: ../maps.html

## Handles

Slots are pretty good for shuttling primitive data between C++ and Wren, but they
have two limitations:

1. **They are short-lived.** As soon as you execute some more Wren code, the
    slot array is invalidated. You can't use a slot to persistently keep track
    of some object.

2. **They only support primitive types.** A slot can hold a value of any type,
    but what we've seen so far doesn't let you *do* anything with values that
    aren't simple primitive ones. If you want to grab a reference to, say, an
    instance of some class, how do you do it?

To address those, we have handles. A handle wraps a reference to an object of
any kind&mdash;strings, numbers, instances of classes, collections, whatever.
You create a handle of what is in a slot, and send the wrapped object back to
Wren, using this:

<pre class="snippet" data-lang="cpp">
wren::Handle handle = vm.get&lt;wren::Handle>(0);
...
vm.set(1, handle);
</pre>

Setting a slot doesn't invalidate the handle. You can still keep using it.

### Retaining and releasing handles

A handle is an opaque wrapper around an object of any type, but just as
important, it's a *persistent* one. You can keep it around as long as you want.
Even if a garbage collection occurs, Wren will ensure the handle and the object
it wraps are kept safely in memory.

A `Handle` is a `std::unique_ptr`: it can be moved but not copied, and it releases
the object when it goes, or when you call `reset()`. This does not immediately
delete the wrapped object&mdash;after all, there may be other references to the
same object in the program.

A handle must not outlive its VM. Declare it after the VM, and it doesn't.

Now we know how to pass values between Wren and C++, but we don't know how to
actually *do* anything with them. Next, we'll learn how to pass parameters to a
Wren method from C++...

<a class="right" href="calling-wren-from-c.html">Calling Wren from C++ &rarr;</a>
<a href="index.html">&larr; Introduction</a>
