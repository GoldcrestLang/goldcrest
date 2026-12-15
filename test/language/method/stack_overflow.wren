class Recurse {
  static forever(n) { forever(n + 1) } // expect runtime error: Stack overflow.
  static down(n) { n == 0 ? "bottom" : down(n - 1) }
}

System.print(Recurse.down(10000)) // expect: bottom

var fiber = Fiber.new { Recurse.forever(0) }
System.print(fiber.try()) // expect: Stack overflow.

var fn
fn = Fn.new { fn.call() }
System.print(Fiber.new { fn.call() }.try()) // expect: Stack overflow.

Recurse.forever(0)
