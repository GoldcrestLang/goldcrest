// Not a number is neither before, after nor equal to anything.
var nan = Num.nan
System.print(nan == nan) // expect: false
System.print(nan != nan) // expect: true
System.print(nan < 1) // expect: false
System.print(nan > 1) // expect: false
System.print(nan <= 1) // expect: false
System.print(nan >= 1) // expect: false
System.print(1 < nan) // expect: false
System.print(1 >= nan) // expect: false
System.print((nan + 1).isNan) // expect: true

// It is not an index or an iterator of anything either.
System.print(Fiber.new { [1, 2][nan] }.try()) // expect: Subscript must be an integer.
System.print(Fiber.new { [1, 2].iterate(nan) }.try()) // expect: Iterator must be an integer.
