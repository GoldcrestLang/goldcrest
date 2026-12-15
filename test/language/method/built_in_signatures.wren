// A class can have any of the methods that the built-in types have, and is asked
// for them in every way there is to call one.
class Echo {
  construct new(name) { _name = name }

  +(other) { "%(_name) + %(other)" }
  -(other) { "%(_name) - %(other)" }
  *(other) { "%(_name) * %(other)" }
  /(other) { "%(_name) / %(other)" }
  <(other) { "%(_name) < %(other)" }
  >(other) { "%(_name) > %(other)" }
  <=(other) { "%(_name) <= %(other)" }
  >=(other) { "%(_name) >= %(other)" }
  ==(other) { "%(_name) == %(other)" }
  !=(other) { "%(_name) != %(other)" }
  [index] { "%(_name)[%(index)]" }
  iterate(iterator) { iterator == null ? 1 : (iterator < 2 ? iterator + 1 : false) }
  iteratorValue(iterator) { "%(_name) at %(iterator)" }
}

class Louder is Echo {
  construct new(name) { super(name) }

  +(other) { super(other) + "!" }
}

var echo = Echo.new("a")
System.print(echo + 1) // expect: a + 1
System.print(echo - 1) // expect: a - 1
System.print(echo * 1) // expect: a * 1
System.print(echo / 1) // expect: a / 1
System.print(echo < 1) // expect: a < 1
System.print(echo > 1) // expect: a > 1
System.print(echo <= 1) // expect: a <= 1
System.print(echo >= 1) // expect: a >= 1
System.print(echo == 1) // expect: a == 1
System.print(echo != 1) // expect: a != 1
System.print(echo[1]) // expect: a[1]
for (value in echo) System.print(value)
// expect: a at 1
// expect: a at 2

var louder = Louder.new("b")
System.print(louder + 1) // expect: b + 1!
System.print(louder[1]) // expect: b[1]

// The other way round the number is asked, which knows only numbers.
System.print(Fiber.new { 1 + echo }.try()) // expect: Right operand must be a number.
System.print(Fiber.new { 1 <= echo }.try()) // expect: Right operand must be a number.
System.print(1 == echo) // expect: false
System.print(1 != echo) // expect: true

// So do null, booleans and strings.
System.print(null == echo) // expect: false
System.print(null == null) // expect: true
System.print(null != false) // expect: true
System.print(true == echo) // expect: false
System.print(true == true) // expect: true
System.print(false != 0) // expect: true
System.print("ab" == "a" + "b") // expect: true
System.print("ab" != "a") // expect: true
System.print("1" == 1) // expect: false

// And a class.
System.print(Echo == Echo) // expect: true
System.print(Echo != Louder) // expect: true

System.print([1, 2][-1]) // expect: 2
System.print([1, 2, 3][0..1]) // expect: [1, 2]
System.print({"key": "value"}["key"]) // expect: value
System.print("string"[1]) // expect: t
