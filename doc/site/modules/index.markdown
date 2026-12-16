^title Modules

Goldcrest comes with two kinds of modules, the core module (built-in),
and a few optional modules that the host embedding Goldcrest can enable.

## Core module

The core module is built directly into the VM and is implicitly
imported by every other module. You don't need to `import` anything to use it.
It contains objects and types for the language itself like [numbers][] and [strings][].

Because Goldcrest is designed for [embedding in applications][embedding], its
core module is minimal and is focused on working with objects within Goldcrest.
For stuff like file IO, graphics, etc., it is up to the host application to
provide interfaces for this.

[numbers]: core/num.html
[strings]: core/string.html

## Optional modules

Optional modules are available in the Goldcrest project, but whether they are included is
up to the host. They are written in Goldcrest and C++, with no external dependencies, and
are a part of every build by default.

The VM itself doesn't *need* them to function. Defining `GOLDCREST_OPT_META` or
`GOLDCREST_OPT_RANDOM` as 0 when it is compiled leaves them out, so check if your
host has them available.

So far there are a few optional modules:

* [meta docs](meta)
* [random docs](random)

