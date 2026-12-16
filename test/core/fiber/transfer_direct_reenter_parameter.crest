var fiber

// The fiber has started, although it has not got far.
fiber = Fiber.new {|a|
  var b = [fiber.transfer(), fiber.transfer("b"), "c"]
  System.print(a) // expect: a
  System.print(b) // expect: [null, b, c]
}

fiber.call("a")
