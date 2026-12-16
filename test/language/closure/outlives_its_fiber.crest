// A closure keeps the variables of a fiber that is never resumed.
class Make {
  static suspended() {
    var fiber = Fiber.new {
      var list = ["a", "b", "c"]
      Fiber.yield(Fn.new { list })
    }
    return fiber.call()
  }

  static aborted() {
    var closure
    Fiber.new {
      var list = ["d", "e", "f"]
      closure = Fn.new { list }
      Fiber.abort("Stop.")
    }.try()
    return closure
  }
}

var suspended = Make.suspended()
var aborted = Make.aborted()

System.gc()
var junk = []
for (i in 0...1000) junk.add([i, "junk %(i)"])

System.print(suspended.call()) // expect: [a, b, c]
System.print(aborted.call()) // expect: [d, e, f]
