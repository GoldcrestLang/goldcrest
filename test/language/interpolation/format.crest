var pi = 3.14159

// Decimals.
System.print("%.2(pi)") // expect: 3.14
System.print("%.2f(pi)") // expect: 3.14
System.print("%.0(2.6) and %.1(-0.25)") // expect: 3 and -0.2
System.print("%.3(2)") // expect: 2.000

// Width and alignment.
System.print("[%8(pi)]") // expect: [ 3.14159]
System.print("[%8.2(pi)]") // expect: [    3.14]
System.print("[%<8.2(pi)]") // expect: [3.14    ]
System.print("[%^8.2(pi)]") // expect: [  3.14  ]
System.print("[%6("abc")]") // expect: [abc   ]
System.print("[%>6("abc")]") // expect: [   abc]
System.print("[%^6("abc")]") // expect: [ abc  ]
System.print("[%2("abc")]") // expect: [abc]

// Signs and zeros.
System.print("%+(5) %+(-5) %+(0)") // expect: +5 -5 +0
System.print("%03(7) %03(-7) %+06.1(2.5)") // expect: 007 -07 +002.5

// Other notations.
System.print("%x(255) %X(255) %b(5) %o(8)") // expect: ff FF 101 10
System.print("%04x(255) %x(-255)") // expect: 00ff -ff
System.print("%.2e(12345) %.3g(12345) %g(0.5)") // expect: 1.23e+04 1.23e+04 0.5

// What is not a number is formatted as its string.
class Vector {
  construct new(x, y) {
    _x = x
    _y = y
  }
  toString { "(%.1(_x), %.1(_y))" }
}
System.print("[%12(Vector.new(1, 2))]") // expect: [(1.0, 2.0)  ]
System.print("[%5(true)] [%>5(null)] [%8([1, 2])]") // expect: [true ] [ null] [[1, 2]  ]
System.print("[%.2("abc")]") // expect: [ab]

// The expression can be any, also one with a format in it.
System.print("%.1(1 + 2 * 3) %>6("%.1(pi)")") // expect: 7.0    3.1
System.print("%.1(
  pi
)") // expect: 3.1

// The same as elsewhere, without a format.
System.print("\%.2(pi) %(pi)") // expect: %.2(pi) 3.14159
