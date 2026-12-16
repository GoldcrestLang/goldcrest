class Counter {
  construct new() {
    _count = 1
    __made = 5
  }

  add(n) { _count += n }

  addLater(n) {
    return Fn.new {
      _count += n
      return Fn.new { _count *= n }
    }
  }

  static made { __made -= 1 }
}

var counter = Counter.new()
System.print(counter.add(2)) // expect: 3
System.print(counter.add(2)) // expect: 5
System.print(counter.addLater(3).call().call()) // expect: 24
System.print(Counter.made) // expect: 4
System.print(Counter.made) // expect: 3
