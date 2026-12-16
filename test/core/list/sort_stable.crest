// Elements that are neither before the other stay in the order they were.
var list = []
for (i in 0...200) list.add([(i * 37) % 10, i])
list.sort {|a, b| a[0] < b[0] }

var sorted = true
for (i in 1...200) {
  var a = list[i - 1]
  var b = list[i]
  if (a[0] > b[0] || (a[0] == b[0] && a[1] >= b[1])) sorted = false
}
System.print(sorted) // expect: true
