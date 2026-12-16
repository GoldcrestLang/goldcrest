This contains the automated validation suite for the VM and built-in libraries.

* `benchmark/` - Performance tests. These aren't strictly pass/fail, but let us
  compare performance both against other languages and against previous builds
  of Wren itself.

* `core/` - Tests for the built in core library, mainly methods on the core
  classes. If a bug is in `wren_core.cpp` or `wren_value.cpp`, it will most likely
  break one of these tests.

* `fuzz/` - A fuzz target for AFL++, which looks for scripts that crash the VM.
  `fuzz.cpp` says how to build and run it. A crash that it finds gets a test in
  one of the other directories.

* `language/` - Tests of the language itself, its grammar and runtime
  semantics. If a bug is in `wren_compiler.cpp` or `wren_vm.cpp`, it will most
  likely break one of these tests. This includes tests for the syntax for the
  literal forms of the core classes.

* `limit/` - Tests for various hardcoded limits. The language doesn't
  officially *specify* these limits, but the Wren implementation has them.
  These tests ensure that limit behavior is well-defined and tested.