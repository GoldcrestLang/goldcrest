var a
var b

a = Fiber.new { b.try() }
b = Fiber.new {
  a.transfer()
  Fiber.abort("Nobody tries.") // expect runtime error: Nobody tries.
}

a.call()
System.print("main") // expect: main
b.transfer()
System.print("not reached")
