class Foo {
  static bar {}
}

Foo.bus // expect runtime error: Foo metaclass does not implement 'bus'.
