var counter = 1

class Foo {
  construct new() {}
  bar() {
    counter = 2 // expect runtime error: Foo does not implement 'counter=(_)'. Methods see a variable of the module only if its name is capitalized: 'counter' is not.
  }
}

Foo.new().bar()
