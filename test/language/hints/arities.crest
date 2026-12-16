class Foo {
  static bar(a, b) {}
  static bar {}
  static bar=(value) {}
  static baz {}
}

// The shortest first.
Foo.bar(1) // expect runtime error: Foo metaclass does not implement 'bar(_)'. There is 'bar', 'bar=(_)' and 'bar(_,_)'.
