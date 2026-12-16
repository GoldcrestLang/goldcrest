class Box {
  construct new(value) { _value = value }
  value {
    System.print("get %(_value)")
    return _value
  }
  value=(v) {
    System.print("set %(v)")
    _value = v
    return "what the setter returns"
  }
  itself {
    System.print("itself")
    return this
  }
  double() { value *= 2 }
  triple() { this.value *= 3 }
  static total { __total }
  static total=(v) { __total = v }
}

class Loud is Box {
  construct new(value) { super(value) }
  value { 1000 }
  value=(v) { System.print("not called") }
  add() { super.value += 1 }
}

var box = Box.new(1)

// What it is called on is evaluated once.
System.print(box.itself.value += 2)
// expect: itself
// expect: get 1
// expect: set 3
// expect: what the setter returns

box.double()
// expect: get 3
// expect: set 6
box.triple()
// expect: get 6
// expect: set 18

Box.total = 1
Box.total += 1
System.print(Box.total) // expect: 2

Loud.new(5).add()
// expect: get 5
// expect: set 6
