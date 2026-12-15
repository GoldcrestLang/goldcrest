// contains() compares as == does, whatever the element is.
System.print([1, 0].contains(-0)) // expect: true
System.print([0/0].contains(0/0)) // expect: false
System.print([1, 2].contains("1")) // expect: false
System.print(["a", null, true].contains(null)) // expect: true
System.print(["a", null, true].contains(false)) // expect: false
System.print([1..2, String].contains(1..2)) // expect: true
System.print([1..2, String].contains(String)) // expect: true
System.print([].contains(1)) // expect: false

// A list is equal only to itself.
var inner = [1]
System.print([inner].contains(inner)) // expect: true
System.print([inner].contains([1])) // expect: false

// The == of the element is asked, not that of the list's elements.
class Near {
  construct new(value) { _value = value }
  value { _value }
  ==(other) { (other is Near ? other.value : other) - _value < 0.5 }
  static ==(other) { other == "Near" }
}
System.print([3, 2, 1].contains(Near.new(1.2))) // expect: true
System.print([3, 2].contains(Near.new(1.2))) // expect: false
System.print([Near.new(1)].contains(1)) // expect: false
System.print(["Far", "Near"].contains(Near)) // expect: true
System.print([Near].contains("Near")) // expect: false
