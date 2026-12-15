class Base {
  construct new(options) { _name = options["name"] }
  construct make(first, options) { _name = first + options["last"] }
  name { _name }
  describe(options) { "%(_name)%(options["end"])" }
}

class Derived is Base {
  construct new() { super(name: "derived") }
  construct make() { super("a", last: "b") }
  describe(options) { super(end: options["end"] * 2) }
  shout() { describe(end: "!") }
  ask() { super.describe(end: "?") }
}

System.print(Derived.new().name) // expect: derived
System.print(Derived.make().name) // expect: ab
System.print(Derived.new().shout()) // expect: derived!!
System.print(Derived.new().ask()) // expect: derived?
