// Keys of every kind are found again in a large map, also when they have many
// low bits in common, and the removed ones are not.
var check = Fn.new {|name, key|
  var map = {}
  for (i in 0...3000) map[key.call(i)] = i
  for (i in 0...3000) {
    if (i % 3 == 0) map.remove(key.call(i))
  }
  for (i in 3000...4000) map[key.call(i)] = i

  var wrong = 0
  for (i in 0...5000) {
    var expected = i < 3000 && i % 3 == 0 || i >= 4000 ? null : i
    if (map[key.call(i)] != expected) wrong = wrong + 1
    if (map.containsKey(key.call(i)) != (expected != null)) wrong = wrong + 1
  }
  System.print("%(name): %(map.count) keys, %(wrong) wrong")
}

for (step in [1, 2, 7, 16, 480, 1024, 65536, 1048576, 4294967296]) {
  check.call("steps of %(step)") {|i| i * step }
}
// expect: steps of 1: 3000 keys, 0 wrong
// expect: steps of 2: 3000 keys, 0 wrong
// expect: steps of 7: 3000 keys, 0 wrong
// expect: steps of 16: 3000 keys, 0 wrong
// expect: steps of 480: 3000 keys, 0 wrong
// expect: steps of 1024: 3000 keys, 0 wrong
// expect: steps of 65536: 3000 keys, 0 wrong
// expect: steps of 1048576: 3000 keys, 0 wrong
// expect: steps of 4294967296: 3000 keys, 0 wrong

check.call("negative") {|i| -1 - i } // expect: negative: 3000 keys, 0 wrong
check.call("fractions") {|i| i / 4 } // expect: fractions: 3000 keys, 0 wrong
check.call("ranges") {|i| i..i + 1 } // expect: ranges: 3000 keys, 0 wrong
check.call("strings") {|i| i.toString } // expect: strings: 3000 keys, 0 wrong

// Not a number is a key like any other, and so is what is not finite.
var odd = {}
for (i in 0...20) odd[i] = i
odd[Num.nan] = "nan"
odd[Num.infinity] = "infinity"
odd[-Num.infinity] = "-infinity"
odd[2147483647] = "largest"
odd[-2147483648] = "smallest"
System.print(odd[Num.nan]) // expect: nan
System.print(odd[Num.infinity]) // expect: infinity
System.print(odd[-Num.infinity]) // expect: -infinity
System.print(odd[2147483647]) // expect: largest
System.print(odd[-2147483648]) // expect: smallest
System.print(odd[2147483648]) // expect: null
System.print(odd[0.5]) // expect: null

// The subscript of a map tells about a key that cannot be one.
System.print(Fiber.new { odd[[]] }.try()) // expect: Key must be a value type.
