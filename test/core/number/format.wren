System.print(3.14159.format(".2")) // expect: 3.14
System.print(3.14159.format("")) // expect: 3.14159
System.print(1e30.format("")) // expect: 1e+30
System.print(1e21.format(".0")) // expect: 1000000000000000000000
System.print((0.1 + 0.2).format(".17g")) // expect: 0.30000000000000004
System.print(Num.largest.format(".99").count) // expect: 409
System.print(Num.smallest.format("e")) // expect: 2.225074e-308

// Rounding is of the exact value, and to even in the middle.
System.print(0.5.format(".0")) // expect: 0
System.print(1.5.format(".0")) // expect: 2
System.print(1.005.format(".2")) // expect: 1.00
System.print((-0.001).format(".2")) // expect: -0.00

// Not numbers of the usual kind.
System.print("[" + Num.nan.format("+06.2") + "]") // expect: [   nan]
System.print("[" + Num.infinity.format("+") + "]") // expect: [+infinity]
System.print("[" + (-Num.infinity).format("<12.2") + "]") // expect: [-infinity   ]

System.print(0.format("x")) // expect: 0
System.print(9007199254740991.format("x")) // expect: 1fffffffffffff
System.print((-5).format("08b")) // expect: -0000101
System.print(5.format("999").count) // expect: 999

for (format in ["f2", ".", ".100", "1000", "5 ", " 5", "-5", "<<", "0", "0x", ".2x", "d", "\%", "{}", "99999999999"]) {
  var error = Fiber.new { 1.format(format) }.try()
  if (error != "Invalid format '%(format)'.") System.print("%(format): %(error)")
}
for (format in ["x", "X", "b", "o"]) {
  for (value in [1.5, Num.infinity, Num.nan, 1e20, -1e20]) {
    var error = Fiber.new { value.format(format) }.try()
    if (error != "Format '%(format)' is only for integers.") System.print("%(value) %(format): %(error)")
  }
}
