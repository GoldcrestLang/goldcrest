var a
var b

a = Fiber.new {
  System.print("a") // expect: a
  b.call()
}

b = Fiber.new {
  System.print("b") // expect: b
  a.call() // expect runtime error: Fiber has already been called.
}

a.transfer()
