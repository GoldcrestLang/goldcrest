^title Storing C++ Data

An embedded language often needs to work with native data. You may want a
pointer to some memory managed by your program, or maybe you want to store a chunk
of data more efficiently than Goldcrest's dynamism allows. You may want a Goldcrest
object that represents a native resource like a file handle or database connection.

For those cases, you can define a **foreign class**, a chimera whose state is
half Goldcrest and half C++. It is a real Goldcrest class with a name, constructor,
and methods. You can define methods on it written in Goldcrest, or [foreign
methods][] written in C++. It produces real Goldcrest objects that you can pass
around, do `is` checks on, etc. But it also wraps a C++ object that is opaque to
Goldcrest.

[foreign methods]: calling-c-from-goldcrest.html

## Defining a Foreign Class

You define one like so:

<pre class="snippet">
foreign class Point {
  // ...
}
</pre>

The `foreign` keyword tells Goldcrest to loop in the host application when it
constructs instances of the class. To do that, Goldcrest needs a C++ function it
can call. When you [configure the VM][], you set `foreignClass` to a function that
finds it:

[configure the vm]: configuring-the-vm.html

<pre class="snippet" data-lang="cpp">
options.foreignClass = [](std::string_view module, std::string_view className)
    -> goldcrest::ForeignClass
{
  if (className == "Point") return {.allocate = pointAllocate};
  return {};
};
</pre>

Goldcrest asks this once when a foreign class declaration is executed. It passes in
the name of the module containing the foreign class, and the name of the class being
declared.

A `goldcrest::ForeignClass` is a pair of function pointers. The first, `allocate`, is
called by Goldcrest whenever an instance of the foreign class is created. (We'll get
to the optional `finalize` later.) It has the same signature as a foreign method:

<pre class="snippet" data-lang="cpp">
void pointAllocate(goldcrest::Vm& vm);
</pre>

## Initializing an Instance

When you create an instance of a foreign class by calling one its
[constructors][], Goldcrest invokes the `allocate` function you gave it. Your
primary responsibility in there is to create the object. You do that by calling
`emplace()` with the type of the data:

[constructors]: ../classes.html#constructors

<pre class="snippet" data-lang="cpp">
struct Point
{
  double x;
  double y;
};

void pointAllocate(goldcrest::Vm& vm)
{
  vm.emplace&lt;Point>(0, 0, vm.get&lt;double>(1), vm.get&lt;double>(2));
}
</pre>

Like other [slot manipulation functions][slot], it both reads from and writes to
the slot array. It has two parameters for that, since it can also be used in
other foreign methods:

[slot]: slots-and-handles.html

* The first is the destination slot where the new foreign object should be placed.
  When you're calling this in a foreign class's allocate function, this should be
  0.

* The second is the slot where the foreign class being constructed can be found.
  When the VM calls an allocate function, the class itself is already in slot 0, so
  you'll pass 0 for this too.

The rest is what the C++ object is made from. It returns a reference to the new
object.

Any parameters passed to the constructor are available in the slots after zero.
That way you can initialize the foreign data based on values passed to the
constructor from Goldcrest.

If you want raw memory instead, `setNewForeign()` takes the number of bytes and
returns a pointer to them.

After the allocate function returns, the class's constructor in Goldcrest is run
and execution proceeds like normal. From here on out, within Goldcrest, it appears
you have a normal instance of a class. It just happens to have some extra bytes
hiding inside it that can be accessed from foreign methods.

## Accessing Foreign Data

Typically, the way you make use of the data stored in an instance of a foreign
class is through other foreign methods. Those are usually defined on the same
foreign class, but can be defined on other classes as well. Goldcrest doesn't
care.

Once you have a foreign instance in a slot, you can access its data by calling:

<pre class="snippet" data-lang="cpp">
Point& point = vm.foreign&lt;Point>(0);
</pre>

As usual, the API doesn't do any type checking, so it's on you to make sure the
object in that slot actually *is* an instance of a foreign class with that data.

You can now freely read and modify the data. They're your bits, Goldcrest just
holds them for you.

## Freeing Resources

If your foreign instances are just holding memory and you're OK with Goldcrest's
garbage collector managing the lifetime of that memory, then you're done.
Goldcrest will keep the bytes around as long as there is still a reference to
them. When the instance is no longer reachable, eventually the garbage collector
will do its thing and free the memory.

But, often, your foreign data refers to some resource whose lifetime needs to
be explicitly managed. For example, if you have a foreign object that wraps an
open file handle, you need to ensure that handle doesn't get left open when the
GC frees the foreign instance.

Of course, you can (and usually should) add a method on your foreign class, like
`close()` so the user can explicitly release the resource managed by the object.
But if they forget to do that and the object is no longer reachable, you want to
make sure the resource isn't leaked.

To that end, you can also provide a *finalizer*. That's the other function in
`ForeignClass`. If you provide it, then Goldcrest will invoke it when an instance
of your foreign class is about to be freed by the garbage collector. This gives
you one last chance to clean up the object's resources. Goldcrest does not run the
destructor of the C++ object by itself, so if it has one that matters, the
finalizer is the place for it.

Because this is called during the middle of a garbage collection, you do not
have unfettered access to the VM. It's not like a normal foreign method where
you can monkey around with slots and other stuff. Doing that while the GC is
running could leave Goldcrest in a weird state.

Instead, the finalizer's signature is only:

<pre class="snippet" data-lang="cpp">
void finalize(void* data);
</pre>

Goldcrest gives you the pointer to your object's data, and that's it. The *only*
thing you should do inside a finalizer is release any external resources referenced
by that memory.

## A Full Example

That's a lot to take in, so let's walk through a full example of a foreign class
with a finalizer and a couple of methods. We'll do a File class that wraps a
`std::ofstream`.

In Goldcrest, the class we want looks like this:

<pre class="snippet">
foreign class File {
  construct create(path) {}

  foreign write(text)
  foreign close()
}
</pre>

So you can create a new file given a path. Once you have one, you can write to
it and then explicitly close it if you want. We also need to make sure the file
gets closed if the user forgets to and the GC cleans up the object.

First, creating and freeing one:

<pre class="snippet" data-lang="cpp">
#include &lt;fstream>
#include &lt;memory>
#include &lt;string>

#include "goldcrest.hpp"

static void fileAllocate(goldcrest::Vm& vm)
{
  if (!vm.holds&lt;std::string_view>(1)) return vm.abortFiber("Path must be a string.");

  vm.emplace&lt;std::ofstream>(0, 0, std::string(vm.get&lt;std::string_view>(1)));
}

static void fileFinalize(void* data)
{
  std::destroy_at(static_cast&lt;std::ofstream*>(data));
}
</pre>

The stream is made right in the memory of the Goldcrest object, from the file path
in the slot array. The finalizer casts the data back to the proper type and
destroys the stream, which closes the file if that has not been done already.

Then there are the two methods:

<pre class="snippet" data-lang="cpp">
static void fileWrite(goldcrest::Vm& vm)
{
  std::ofstream& file = vm.foreign&lt;std::ofstream>(0);

  // Make sure the file is still open.
  if (!file.is_open()) return vm.abortFiber("Cannot write to a closed file.");
  if (!vm.holds&lt;std::string_view>(1)) return vm.abortFiber("Text must be a string.");

  file &lt;&lt; vm.get&lt;std::string_view>(1);
}

static void fileClose(goldcrest::Vm& vm)
{
  vm.foreign&lt;std::ofstream>(0).close();
}
</pre>

Since these are called on the file itself, the foreign object is in slot zero. We
do a little sanity checking to make sure the user isn't writing to a file they
already closed.

Now the VM has to find all of these:

<pre class="snippet" data-lang="cpp">
static goldcrest::ForeignClass findClass(std::string_view module,
                                    std::string_view className)
{
  if (className != "File") return {};
  return {.allocate = fileAllocate, .finalize = fileFinalize};
}

static goldcrest::ForeignMethod findMethod(std::string_view module,
                                      std::string_view className, bool isStatic,
                                      std::string_view signature)
{
  if (className != "File" || isStatic) return nullptr;
  if (signature == "write(_)") return fileWrite;
  if (signature == "close()") return fileClose;
  return nullptr;
}

int main()
{
  goldcrest::Options options;
  options.foreignClass = findClass;
  options.foreignMethod = findMethod;

  goldcrest::Vm vm(options);
  return vm.interpret("my_module", "some code...") ? 0 : 1;
}
</pre>

And that's it, a complete foreign class with a finalizer and a couple of foreign
methods. In Goldcrest, you can use it like so:

<pre class="snippet">
var file = File.create("some/path.txt")
file.write("some text")
file.close()
</pre>

Pretty neat, right? The resulting class looks and feels like a normal Goldcrest
class, but it has the functionality and much of the performance of native C++
code.

<a class="right" href="configuring-the-vm.html">Configuring the VM &rarr;</a>
<a href="calling-c-from-goldcrest.html">&larr; Calling C++ from Goldcrest</a>
