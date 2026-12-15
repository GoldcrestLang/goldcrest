var a = 7
a += 5
System.print(a) // expect: 12
a -= 2
System.print(a) // expect: 10
a *= 3
System.print(a) // expect: 30
a /= 4
System.print(a) // expect: 7.5
a %= 4
System.print(a) // expect: 3.5

var b = 12
b &= 10
System.print(b) // expect: 8
b |= 3
System.print(b) // expect: 11
b ^= 1
System.print(b) // expect: 10
b <<= 3
System.print(b) // expect: 80
b >>= 2
System.print(b) // expect: 20

// Without spaces.
b+=1
System.print(b) // expect: 21
b-=-1
System.print(b) // expect: 22

// Any type with the operator.
var s = "a"
s += "b"
s *= 2
System.print(s) // expect: abab
var l = [1]
l += [2]
System.print(l) // expect: [1, 2]
