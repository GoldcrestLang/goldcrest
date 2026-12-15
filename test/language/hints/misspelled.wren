class Foo {
  static measure(a) {}
}

Foo.mesaure(1) // expect runtime error: Foo metaclass does not implement 'mesaure(_)'. Did you mean 'measure(_)'?
