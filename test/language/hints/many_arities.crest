class Foo {
  static bar() {}
  static bar(a) {}
  static bar(a, b) {}
  static bar(a, b, c) {}
  static bar(a, b, c, d) {}
}

Foo.bar // expect runtime error: Foo metaclass does not implement 'bar'. There is 'bar()', 'bar(_)', 'bar(_,_)', 'bar(_,_,_)' and more.
