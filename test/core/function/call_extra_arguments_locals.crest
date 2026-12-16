// The arguments a function doesn't take must not end up in its local variables.
var f0 = Fn.new {
  var a = "a"
  var b = "b"
  return a + b
}
System.print(f0.call(1, 2, 3)) // expect: ab

var f1 = Fn.new {|x|
  var a = "a"
  var b = "b"
  return x + a + b
}
System.print(f1.call("x", 2, 3)) // expect: xab

// Nor may they be left on the caller's stack.
var sum = 1 + Fn.new {|x| x }.call(10, 20, 30) + 100
System.print(sum) // expect: 111

// A closure over such a local.
var f2 = Fn.new {|x|
  var a = x
  return Fn.new { a = a + 1 }
}
var next = f2.call(5, 50)
next.call()
System.print(next.call()) // expect: 7
