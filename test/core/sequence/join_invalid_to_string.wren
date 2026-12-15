class Foo {
  construct new() {}
  toString { 1 }
}
["a", Foo.new()].join(" ") // expect runtime error: Right operand must be a string.
