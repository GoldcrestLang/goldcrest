// Nothing but the class statement holds the superclass while the class is made.
class Maker {
  static make(n) {
    class Base {
      static number { 5 }
      construct new() {}
      value { "base" }
    }
    return Base
  }
}

class Derived is (Maker.make(1)) {
  construct new() { super() }
}

System.gc()
System.print(Derived.new().value)      // expect: base
System.print(Derived.supertype.number) // expect: 5
