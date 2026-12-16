var a = 2

// The value is the whole expression after it.
a *= 3 + 4
System.print(a) // expect: 14
a -= 1 - 1
System.print(a) // expect: 14
a += true ? 1 : 2
System.print(a) // expect: 15
a += false || 5
System.print(a) // expect: 20

// It is an expression, from right to left.
var b = 1
a += b += 2
System.print([a, b]) // expect: [23, 3]
a = b += 1
System.print([a, b]) // expect: [4, 4]
System.print(a += 1) // expect: 5
System.print("%(a += 1)!") // expect: 6!
System.print(false ? 0 : a += 1) // expect: 7

// On the next line.
a +=
  3
System.print(a) // expect: 10
[a][0] -=

  3

// Not to be taken for one.
var fn = Fn.new {|x| x == -1 }
System.print(fn.call(-1)) // expect: true
System.print(1 +-1) // expect: 0
System.print(3 <= 4) // expect: true
System.print(3 >= 4) // expect: false
