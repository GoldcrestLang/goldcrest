var list = [1, 2, 3]
list[1] += 10
list[-1] *= 2
System.print(list) // expect: [1, 12, 6]

var map = {"a": 1}
map["a"] -= 5
System.print(map["a"]) // expect: -4

// The receiver and the arguments are evaluated once, in order.
var say = Fn.new {|what, value|
  System.print(what)
  return value
}
System.print(say.call("list", list)[say.call("index", 0)] += say.call("value", 5))
// expect: list
// expect: index
// expect: value
// expect: 6
System.print(list) // expect: [6, 12, 6]

var nested = [[1, 2], [3, 4]]
nested[1][0] += nested[0][1] += 5
System.print(nested) // expect: [[1, 7], [10, 4]]

class Grid {
  construct new() { _cells = [1, 2, 3, 4] }
  [x, y] { _cells[y * 2 + x] }
  [x, y]=(v) { _cells[y * 2 + x] = v }
  cells { _cells }
}
var grid = Grid.new()
grid[1, 1] += 10
grid[0, 1] += 20
System.print(grid.cells) // expect: [1, 2, 23, 14]

class Sum {
  static [a, b, c, d, e, f, g, h, i, j, k, l, m, n, o] { a + o }
  static [a, b, c, d, e, f, g, h, i, j, k, l, m, n, o]=(v) { "%(a) %(o) %(v)" }
}
System.print(Sum[1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15] += 4) // expect: 1 15 20
