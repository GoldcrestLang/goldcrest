// A range goes in steps of one from where it starts.
System.print((1..3).contains(2.5)) // expect: false
System.print((1..2.5).contains(2)) // expect: true
System.print((1..2.5).contains(2.5)) // expect: false
System.print((0.5..3).contains(1.5)) // expect: true
System.print((0.5..3).contains(1)) // expect: false
System.print((1..3).contains("1")) // expect: false
System.print((1..3).contains(null)) // expect: false
System.print((1..3).contains(0/0)) // expect: false
System.print((-1..1).contains(-0)) // expect: true
System.print((1...1).contains(1)) // expect: false
System.print((1..1).contains(1)) // expect: true

// The == of the element is asked.
class Any {
  construct new() {}
  ==(other) { other == 3 }
}
System.print((1..3).contains(Any.new())) // expect: true
System.print((1..2).contains(Any.new())) // expect: false
