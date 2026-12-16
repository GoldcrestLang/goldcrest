class Foo {
  static bar(a) {}
}

var error = Fiber.new { Foo.bar() }.try()
System.print(error) // expect: Foo metaclass does not implement 'bar()'. There is 'bar(_)'.
