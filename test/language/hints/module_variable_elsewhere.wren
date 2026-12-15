var total = 1

class Foo {
  // Not a call on this: the variable has nothing to do with it.
  static bar(list) { list.total } // expect runtime error: List does not implement 'total'.
}

Foo.bar([])
