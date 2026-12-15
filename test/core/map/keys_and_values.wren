var map = {"a": 1, "b": 2, 0: 3, null: 2}
map.remove("a")

System.print(map.keys.count) // expect: 3
System.print(map.values.count) // expect: 3
System.print({}.keys.count) // expect: 0

System.print(map.keys.contains("b")) // expect: true
System.print(map.keys.contains("a")) // expect: false
System.print(map.keys.contains(-0)) // expect: true
System.print(map.keys.contains(null)) // expect: true

// What cannot be a key is not among them.
System.print(map.keys.contains([])) // expect: false

System.print(map.values.contains(2)) // expect: true
System.print(map.values.contains("b")) // expect: false
