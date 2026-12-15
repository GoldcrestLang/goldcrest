// The entries are iterated over in the order their keys were added.
var map = {"one": 1, "two": 2, "three": 3}
map["four"] = 4
map[5] = 5
map[null] = 0

System.print(map.keys.toList) // expect: [one, two, three, four, 5, null]
System.print(map.values.toList) // expect: [1, 2, 3, 4, 5, 0]
System.print(map.map {|entry| entry.toString }.toList) // expect: [one:1, two:2, three:3, four:4, 5:5, null:0]
System.print(map) // expect: {one: 1, two: 2, three: 3, four: 4, 5: 5, null: 0}

// A new value leaves the key in its place.
map["one"] = "I"
System.print(map.keys.toList) // expect: [one, two, three, four, 5, null]

// A key removed and added again is the last one.
map.remove("one")
map.remove("three")
System.print(map.keys.toList) // expect: [two, four, 5, null]
map["one"] = 1
System.print(map.keys.toList) // expect: [two, four, 5, null, one]

// And after clearing the map the order starts anew.
map.clear()
map["b"] = 1
map["a"] = 2
System.print(map) // expect: {b: 1, a: 2}
