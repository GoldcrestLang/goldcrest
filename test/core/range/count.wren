System.print((2..5).count) // expect: 4
System.print((2...5).count) // expect: 3
System.print((5..2).count) // expect: 4
System.print((5...2).count) // expect: 3
System.print((3..3).count) // expect: 1
System.print((3...3).count) // expect: 0
System.print((-2..2).count) // expect: 5

// Not from or to an integer.
System.print((1..2.5).count) // expect: 2
System.print((1...2.5).count) // expect: 2
System.print((0.5..2.5).count) // expect: 3
System.print((0.5...2.5).count) // expect: 2
System.print((2.5..1).count) // expect: 2
