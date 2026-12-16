// A foreign method or an allocator that asks for more slots than the fiber has
// room for moves the stack: the locals of its caller move with it.
class Slots {
  foreign static ensure()
}

foreign class Roomy {
  construct new(value) {}
}

System.print(Fiber.new {
  var a = "first"
  var b = ["second"]
  var slots = Slots.ensure()
  b.add("third")
  return "%(a) %(b) %(slots)"
}.call()) // expect: first [second, third] 1 -> 20 (190)

System.print(Fiber.new {
  var a = "first"
  var b = ["second"]
  var roomy = Roomy.new(b)
  b.add("third")
  return "%(a) %(b) %(roomy is Roomy)"
}.call()) // expect: first [second, third] true
