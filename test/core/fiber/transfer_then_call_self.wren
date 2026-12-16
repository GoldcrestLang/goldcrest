var fiber

// It has no caller, but cannot wait for itself either.
fiber = Fiber.new {
  fiber.call() // expect runtime error: Fiber has already been called.
}

fiber.transfer()
