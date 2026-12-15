var a = {1: "one", 2: "two"}
var iterator = a.iterate(null)
a.remove(1)
a.iteratorValue(iterator) // expect runtime error: Invalid map iterator.
