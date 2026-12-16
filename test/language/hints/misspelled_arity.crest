class Foo {
  static measure {}
  static measure(a, b) {}
  static measure(a, b, c) {}
}

// The one with as many parameters, or the nearest number of them.
Foo.mesure(1, 2) // expect runtime error: Foo metaclass does not implement 'mesure(_,_)'. Did you mean 'measure(_,_)'?
