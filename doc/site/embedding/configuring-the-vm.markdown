^title Configuring the VM

When you create a Goldcrest VM, you tweak it by passing in a `goldcrest::Options`.
Since Goldcrest has no global state, you can configure each VM differently if your
application happens to run multiple.

<pre class="snippet" data-lang="cpp">
goldcrest::Options options;
options.write = [](std::string_view text) { std::cout &lt;&lt; text; };
goldcrest::Vm vm(options);
</pre>

All members have useful defaults, so you only set the ones you care about. Most
are a `std::function`, so they can be a function, a lambda that captures
something, or nothing at all. Here is what each does, roughly categorized:

## Binding

The VM is isolated from the outside world. These let the VM request access to
imported code and foreign functionality.

### **`load`**

This is what Goldcrest uses to load an imported module. The VM itself does not know
how to talk to the file system, so when an `import` statement is executed, it relies
on the host application to locate and read the source code for a module.

<pre class="snippet" data-lang="cpp">
options.load = [](std::string_view name) -> std::optional&lt;std::string>
{
  std::ifstream file(std::string(name) + ".crest");
  if (!file) return std::nullopt;
  return std::string(std::istreambuf_iterator&lt;char>(file), {});
};
</pre>

Goldcrest passes in the module's name and gets the source code of that module. It
only asks once for any given module name. Goldcrest caches the result internally so
subsequent imports of the same module use the previously loaded code.

If your host application isn't able to load a module with some name, it should
return `std::nullopt`. Goldcrest will then report that as a runtime error.

If you don't use any `import` statements, you can leave this empty.

### **`resolve`**

By default, a module is called what the `import` statement says. This lets you
decide that, for example to make names relative to the module that has the
`import`:

<pre class="snippet" data-lang="cpp">
options.resolve = [](std::string_view importer, std::string_view name)
    -> std::optional&lt;std::string>
{
  return (std::filesystem::path(importer).parent_path() / name)
      .lexically_normal().generic_string();
};
</pre>

The name it returns is what is passed to `load`, what tells whether two imports are
of the same module, and what stack traces have. If it returns `std::nullopt`, the
import is a runtime error.

### **`host`**

A pointer to an object of your own. Functions that a script calls get it as their
first parameter if they want it, and `vm.host<T>()` returns it. See [this
page][foreign method].

### **`bind()`**

Makes C++ functions the foreign static methods of a class. See [this
page][foreign method] for details.

### **`foreignMethod`**

The function Goldcrest uses to find a foreign method that was not given to `bind()`.
See [this page][foreign method] for details.

[foreign method]: calling-c-from-goldcrest.html

### **`foreignClass`**

The function Goldcrest uses to find how the objects of a foreign class are made.
See [this page][foreign class] for details. If your application defines no foreign
classes, you can leave this empty.

[foreign class]: storing-c-data.html

## Diagnostics

These let you wire up some minimal output so you can tell if your code is doing
what you expect.

### **`write`**

This is called with the text when `System.print()` or the other related functions
are called. This is the minimal connection the VM has with the outside world and
lets you do rudimentary "printf debugging".

Goldcrest does *not* have a default implementation for this. If you leave it
empty, calls to `System.print()` and others silently do nothing.

### **`error`**

Goldcrest uses this to report compile time and runtime errors. It is given a
`goldcrest::Error`:

<pre class="snippet" data-lang="cpp">
struct Error
{
  ErrorType type;
  std::string_view module;
  int line;
  std::string_view message;
};
</pre>

When a compile error occurs, this is called with type `ErrorType::Compile`, the
name of the module and line where the error occurs, and the error message.

Runtime errors include stack traces. To handle this, Goldcrest first calls it with
`ErrorType::Runtime`, no module or line, and the runtime error's message. After
that, it calls it again using type `ErrorType::StackTrace`, once for each line in
the stack trace. Each of those calls has the module and line, and `message` is the
name of the method or function.

If you leave this empty, Goldcrest does not report any errors.

## Stopping a Script

### **`interrupt`**

A script with an endless loop never returns. If you don't trust yours not to do
that, set this. Goldcrest asks it every so often whether the script may go on, with
how long it has been running for:

<pre class="snippet" data-lang="cpp">
options.interrupt = [](goldcrest::Clock::duration running)
    -> std::optional&lt;std::string>
{
  if (running &lt; std::chrono::seconds(5)) return std::nullopt;
  return "The script takes too long.";
};
</pre>

A message stops the script with it as the runtime error. A script can catch that
with `Fiber.try()`, but it is asked about again if it goes on.

The time starts anew with each `interpret()` and `call()`. A foreign method that
shows the script got somewhere can call `vm.restartClock()`, and one that spends
time of its own `vm.leaveOut()`.

## Memory Management

These control how the VM allocates and manages memory.

### **`reallocate`**

This lets you provide a custom memory allocation function. Its signature is:

<pre class="snippet" data-lang="cpp">
void* reallocate(void* memory, std::size_t newSize, void* host);
</pre>

Goldcrest uses this one function to allocate, grow, shrink, and deallocate
memory. When called, `memory` is the existing pointer to the block of memory if
an allocation is being changed or freed. If Goldcrest is requesting new memory,
then `memory` is `nullptr`.

`newSize` is the number of bytes of memory being requested. If memory is being
freed, this is zero. Your function should allocate the proper amount of memory
and return it. `host` is the one in the options.

If you don't provide a custom allocator, the VM uses a default one that relies
on `realloc` and `free`.

### **`initialHeapSize`**

This defines the total number of bytes of memory the VM will allocate before
triggering the first garbage collection. Setting this to a smaller number
reduces the amount of memory Goldcrest will have allocated at one time, but causes
it to collect garbage more frequently.

The default is 10MB.

### **`minHeapSize`**

After a garbage collection occurs, the threshold for the *next* collection is
determined based on the number of bytes remaining in use. This allows Goldcrest
to grow or shrink its memory usage automatically based on how much memory is
actually needed.

This can be used to ensure that the heap does not get *too* small, which can
in turn lead to a large number of collections afterwards as the heap grows
back to a usable size.

The default is 1MB.

### **`heapGrowthPercent`**

Goldcrest tunes the rate of garbage collection based on how much memory is still
in use after a collection. This number controls that. It determines the amount of
additional memory Goldcrest will use after a collection, as a percentage of the
current heap size.

For example, say that this is 50. After a garbage collection, there are 400
bytes of memory still in use. That means the next collection will be triggered
after a total of 600 bytes are allocated (including the 400 already in use.)

Setting this to a smaller number wastes less memory, but triggers more
frequent garbage collections.

The default is 50.

<a href="storing-c-data.html">&larr; Storing C++ Data</a>
