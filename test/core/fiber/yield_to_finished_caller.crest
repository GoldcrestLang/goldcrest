var a
var b

a = Fiber.new { b.call() }
b = Fiber.new {
  a.transfer()
  System.print("b")
  Fiber.yield(1)
}

a.call()
System.print("main") // expect: main
// expect: b
b.transfer()
System.print("not reached")
