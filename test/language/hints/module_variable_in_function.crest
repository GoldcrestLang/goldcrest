var counter = 1

class Foo {
  static bar() {
    Fn.new {
      counter // expect runtime error: Foo metaclass does not implement 'counter'. Methods see a variable of the module only if its name is capitalized: 'counter' is not.
    }.call()
  }
}

Foo.bar()
