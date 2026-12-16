class Call {
  static with(options) { options }
  static [index] { index }
}

// On lines of their own, with a comma after the last one.
var options = Call.with(
  title: "Help",

  width:
    0.5,
  height: 300,
)
System.print(options.count) // expect: 3
System.print(options["width"]) // expect: 0.5

// Any expression.
var wide = true
var name = "a variable"
options = Call.with(name: name, width: wide ? 1 : 0.5, sum: 1 + 2, set: name = "b")
System.print(options["name"]) // expect: a variable
System.print(options["width"]) // expect: 1
System.print(options["sum"]) // expect: 3
System.print(options["set"]) // expect: b

// Keywords are names there.
options = Call.with(class: 1, in: 2, is: 3, true: 4, null: 5, this: 6, while: 7, break: 8)
System.print(options["class"]) // expect: 1
System.print(options["in"]) // expect: 2
System.print(options["true"]) // expect: 4
System.print(options["while"]) // expect: 7
System.print(options["break"]) // expect: 8

// Not to be taken for one.
System.print(Call.with(wide ? name : 2)) // expect: b
System.print(wide ? Call.with(name) : 2) // expect: b
System.print(Call[wide ? name : 2]) // expect: b

// Without spaces.
System.print(Call.with(a:1)) // expect: {a: 1}

// In order.
var say = Fn.new {|what|
  System.print(what)
  return what
}
Call.with(one: say.call(1), two: say.call(2))
// expect: 1
// expect: 2
