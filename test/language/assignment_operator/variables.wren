var module = 1
{
  var local = 10
  local += 1
  System.print(local) // expect: 11

  var fn = Fn.new {
    local += 1
    module += 1
    var inner = Fn.new { local *= 2 }
    return inner.call()
  }
  System.print(fn.call()) // expect: 24
  System.print(local) // expect: 24
}
System.print(module) // expect: 2

for (i in 1..3) {
  i *= 10
  System.print(i)
  // expect: 10
  // expect: 20
  // expect: 30
}
