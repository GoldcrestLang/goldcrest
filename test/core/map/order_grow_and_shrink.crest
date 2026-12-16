// The order survives the map growing, filling up with removed entries and
// getting smaller again: it is compared with a list that has the same keys.
var map = {}
var keys = []

var check = Fn.new {|step|
  var same = map.count == keys.count
  var i = 0
  for (entry in map) {
    if (entry.key != keys[i] || entry.value != -keys[i]) same = false
    i = i + 1
  }
  if (i != keys.count) same = false
  for (key in keys) {
    if (map[key] != -key) same = false
  }
  System.print("%(step): %(map.count) %(same)")
}

var add = Fn.new {|key|
  if (!map.containsKey(key)) keys.add(key)
  map[key] = -key
}
var remove = Fn.new {|key|
  if (map.remove(key) != null) keys.remove(key)
}

for (i in 0...500) add.call((i * 7919) % 1009)
check.call("grown") // expect: grown: 500 true

for (i in 0...500) {
  if (i % 3 != 0) remove.call((i * 7919) % 1009)
}
check.call("thinned out") // expect: thinned out: 167 true

for (i in 500...800) {
  add.call((i * 7919) % 1009)
  remove.call(((i - 250) * 7919) % 1009)
}
check.call("churned") // expect: churned: 334 true

while (keys.count > 5) remove.call(keys[keys.count / 2 - (keys.count % 2) / 2])
check.call("nearly empty") // expect: nearly empty: 5 true

for (i in 2000...2010) add.call(i)
check.call("smaller") // expect: smaller: 15 true

for (i in 2010...2200) add.call(i)
check.call("grown again") // expect: grown again: 205 true
