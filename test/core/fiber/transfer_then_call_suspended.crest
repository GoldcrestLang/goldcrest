var a
var b

// A fiber that is left by a transfer does not wait, so it can be called.
a = Fiber.new {
  b.transfer()
  System.print("a") // expect: a
}

b = Fiber.new {
  a.call()
  System.print("b") // expect: b
}

a.transfer()
System.print("not reached")
