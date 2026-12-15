// Lists of every size up to 70, in several orders, against an order known
// beforehand.
var wrong = 0
var check = Fn.new {|size, element|
  var list = []
  for (i in 0...size) list.add(element.call(i))
  list.sort()
  for (i in 0...size) if (list[i] != i) wrong = wrong + 1
  if (list.count != size) wrong = wrong + 1
}

for (size in 0..70) {
  check.call(size) {|i| i }
  check.call(size) {|i| size - 1 - i }
  // 71 is prime and 73 too: every number below them once.
  if (size == 70) {
    for (step in 2..70) {
      check.call(71) {|i| (i * step) % 71 }
      check.call(73) {|i| (i * step) % 73 }
    }
  }
}
System.print(wrong) // expect: 0

// A comparer that lets equal elements go before each other.
System.print([2, 1, 2, 3, 1, 2, 3, 1, 1, 2, 3].sort {|a, b| a <= b }) // expect: [1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3]

// A long list that is in order already is neither slow nor deep.
var long = (0...100000).toList.sort()
System.print(long[0]) // expect: 0
System.print(long[-1]) // expect: 99999
