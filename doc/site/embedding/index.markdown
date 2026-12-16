^title Embedding

Goldcrest is designed to be a scripting language that lives inside a host
application, so the embedding API is as important as any of its language
features. Designing this API well requires satisfying several constraints:

1. **Goldcrest is dynamically typed, but C++ is not.** A variable can hold a value
   of any type in Goldcrest, but that's not the case in C++ unless you use some
   sort of variant type, which ultimately just kicks the problem down the road.
   Eventually, we have to move data across the boundary between statically and
   dynamically typed code.

2. **Goldcrest uses garbage collection, but C++ ties lifetimes to scopes.** GC adds
   a few constraints on the API. The VM must be able to find every Goldcrest object
   that is still usable, even if that object is being referenced from native
   code. Otherwise, Goldcrest could free an object that's still in use.

    Also, we ideally don't want to let native code see a bare pointer to a
    chunk of memory managed by Goldcrest. Many garbage collection strategies
    involve [moving objects][] in memory. If we allow native code to point
    directly to an object, that pointer will be left dangling when the object
    moves. Goldcrest's GC doesn't move objects today, but we would like to keep
    that option for the future.

3. **The embedding API needs to be fast.** Users may add layers of abstraction
   on top of the API to make it more pleasant to work with, but the base API
   defines the *maximum* performance you can get out of the system. It's the
   bottom of the stack, so there's no way for a user to optimize around it if
   it's too slow. There is no lower level alternative.

4. **We want the API to be pleasant to use.** Most functions you'd like a script
   to call need no more than their name and one line to [bind][] them. What is
   underneath, the [slots][], is there when you need it.

[moving objects]: https://en.wikipedia.org/wiki/Tracing_garbage_collection#Copying_vs._mark-and-sweep_vs._mark-and-don.27t-sweep
[bind]: calling-c-from-goldcrest.html
[slots]: slots-and-handles.html

### Performance and safety

When code is safely snuggled within the confines of the VM, it's pretty safe.
Method calls are dynamically checked and generate runtime errors which can be
caught and handled. The stack grows if it gets close to overflowing. In general,
when you're within Goldcrest code, it tries very hard to avoid crashing and
burning.

This is why you use a high level language after all&mdash;it's safer and more
productive than C++. C++, meanwhile, really assumes you know what you're doing.
You can cast pointers in invalid ways, misinterpret bits, use memory after
freeing it, etc. What you get in return is blazing performance.

Goldcrest's embedding API defines the border between those worlds, and takes on
some of the characteristics of C++. When you call any of the embedding API
functions, it assumes you are calling them correctly. If you invoke a Goldcrest
method that expects three arguments, it trusts that you gave it three arguments.

In debug builds, Goldcrest has assertions to check as many things as it can, but
in release builds, Goldcrest expects you to do the right thing. This means you
need to take care when using the embedding API, just like you do in all C++ code
you write. In return, you get an API that is quite fast.

## Including Goldcrest

Goldcrest is C++26. There are two ways to get the VM into your program:

1.  **With CMake.** Add Goldcrest's directory and link to its target, which
    brings the include path along:

        add_subdirectory(goldcrest)
        target_link_libraries(my_program PRIVATE goldcrest)

2.  **Include the source directly in your application.** Add the source files in
    `src/vm` and `src/optional` to your project, and these two directories and
    `src/include` to its include path.

In either case, everything there is for a host is in one header, in the
namespace `goldcrest`:

<pre class="snippet" data-lang="cpp">
#include "goldcrest.hpp"
</pre>

Goldcrest depends only on the C++ standard library.

## Creating a Goldcrest VM

Once you've integrated the code into your executable, you need to create a
virtual machine. What it is to be like goes into a `goldcrest::Options`. That has
reasonable defaults for everything. We'll [learn more][configuration] about what
you can set later, but for now we'll just add `write`, so that we can print text.

It is a function that does something with the output that Goldcrest sends us
from `System.print` (or `System.write`). The newline at the end of a line comes
in a piece of its own.

<pre class="snippet" data-lang="cpp">
goldcrest::Options options;
options.write = [](std::string_view text) { std::cout &lt;&lt; text; };
</pre>

[configuration]: configuring-the-vm.html

With this ready, you can create the VM:

<pre class="snippet" data-lang="cpp">
goldcrest::Vm vm(options);
</pre>

This allocates memory for a new VM and initializes it. Goldcrest has no global
state, so every single bit of data Goldcrest uses is bundled up inside the `Vm`. You
can have multiple Goldcrest VMs running independently of each other without any
problems, even concurrently on different threads.

The VM keeps its own copy of the options. It can't be copied or moved itself,
since the C++ functions that scripts call are given a reference to it.

## Executing Goldcrest code

You execute a string of Goldcrest source code like so:

<pre class="snippet" data-lang="cpp">
const goldcrest::Result result = vm.interpret(
    "my_module",
    "System.print(\"I am running in a VM!\")");
</pre>

The string is a series of one or more statements separated by newlines. Goldcrest
copies what it needs of it, so you can free it after calling this. When you call
`interpret()`, Goldcrest first compiles your source to bytecode. If an error
occurs, it returns immediately with `goldcrest::Failure::Compile`.

Otherwise, Goldcrest spins up a new [fiber][] and executes the code in that.
Your code can in turn spawn whatever other fibers it wants. It keeps running
fibers until they all complete or one [suspends].

[fiber]: ../concurrency.html
[suspends]: ../modules/core/fiber.html#fiber.suspend()

If a [runtime error][] occurs (and another fiber doesn't handle it), Goldcrest
aborts fibers all the way back to the main one and returns
`goldcrest::Failure::Runtime`.

[runtime error]: ../error-handling.html

A `Result` is a `std::expected<void, Failure>`, so it converts to `true` if all
went well:

<pre class="snippet" data-lang="cpp">
if (!vm.interpret("my_module", source)) return 1;
</pre>

The first argument is the name of the module that the code runs in. Top-level
names defined in one call can be accessed in later ones with the same module.
It's similar to a REPL session.

## Shutting down a VM

A `Vm` frees all of its memory when it goes out of scope. Whatever you still have
of it has to be gone by then, and that means the [handles][]: declare them after
the VM, or in a class after the member that is the VM, and C++ does it in the
right order.

[handles]: slots-and-handles.html#handles

## A complete example

Below is a complete example of the above.

<pre class="snippet" data-lang="cpp">
#include &lt;iostream>

#include "goldcrest.hpp"

static void reportError(const goldcrest::Error& error)
{
  switch (error.type)
  {
    case goldcrest::ErrorType::Compile:
      std::cerr &lt;&lt; "[" &lt;&lt; error.module &lt;&lt; " line " &lt;&lt; error.line
                &lt;&lt; "] [Error] " &lt;&lt; error.message &lt;&lt; "\n";
      break;

    case goldcrest::ErrorType::StackTrace:
      std::cerr &lt;&lt; "[" &lt;&lt; error.module &lt;&lt; " line " &lt;&lt; error.line
                &lt;&lt; "] in " &lt;&lt; error.message &lt;&lt; "\n";
      break;

    case goldcrest::ErrorType::Runtime:
      std::cerr &lt;&lt; "[Runtime Error] " &lt;&lt; error.message &lt;&lt; "\n";
      break;
  }
}

int main()
{
  goldcrest::Options options;
  options.write = [](std::string_view text) { std::cout &lt;&lt; text; };
  options.error = reportError;

  goldcrest::Vm vm(options);
  const goldcrest::Result result =
      vm.interpret("main", "System.print(\"I am running in a VM!\")");

  if (result) std::cout &lt;&lt; "Success!\n";
  else if (result.error() == goldcrest::Failure::Compile) std::cout &lt;&lt; "Compile Error!\n";
  else std::cout &lt;&lt; "Runtime Error!\n";
}
</pre>

Next, we'll learn to make that VM do useful stuff...

<a class="right" href="slots-and-handles.html">Slots and Handles &rarr;</a>
