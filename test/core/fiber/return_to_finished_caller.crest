var a
var b

a = Fiber.new {
  b.call()
  System.print("a") // expect: a
}

b = Fiber.new {
  a.transfer()
  System.print("b")
}

a.call()
System.print("main") // expect: main
// expect: b

// The fiber that called b did not wait for it to end, and has ended itself. There
// is nothing to go back to.
b.transfer()
System.print("not reached")
