// Removing keys while iterating over the map skips no entry and repeats none.
var map = {}
for (i in 0...100) map[i] = i

var seen = 0
for (key in map.keys) {
  seen = seen + 1
  if (key % 10 != 0) map.remove(key)
}
System.print(seen) // expect: 100
System.print(map.keys.toList) // expect: [0, 10, 20, 30, 40, 50, 60, 70, 80, 90]

// One that was not reached yet is not seen.
seen = []
for (entry in map) {
  seen.add(entry.key)
  map.remove(entry.key + 10)
}
System.print(seen) // expect: [0, 20, 40, 60, 80]

// Nor does a new value disturb it.
for (key in map.keys) map[key] = key / 20
System.print(map) // expect: {0: 0, 20: 1, 40: 2, 60: 3, 80: 4}

// All of them, the last included.
for (key in map.keys) map.remove(key)
System.print(map) // expect: {}

// Taking the first until there is none.
for (i in 0...1000) map[i] = i
var sum = 0
while (!map.isEmpty) {
  for (key in map.keys) {
    sum = sum + map.remove(key)
    break
  }
}
System.print(sum) // expect: 499500
