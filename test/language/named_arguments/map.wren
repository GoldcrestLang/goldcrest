class Window {
  construct new(options) { _options = options }
  [name] { _options[name] }
  count { _options.count }

  static open(title, options) { "%(title) %(options["width"])" }
  static each(options, fn) { fn.call(options["times"]) }
  static of(options) { options }
}

// They are a map, in the place of the last argument.
var window = Window.new(title: "Help", width: 0.5)
System.print(window["title"]) // expect: Help
System.print(window["width"]) // expect: 0.5
System.print(window.count) // expect: 2
System.print(Window.of(a: 1) is Map) // expect: true
System.print(Window.of(a: 1)) // expect: {a: 1}

// After others.
System.print(Window.open("Help", width: 2)) // expect: Help 2

// Before a block.
System.print(Window.each(times: 3) {|n| n * 2 }) // expect: 6

// For a function.
var fn = Fn.new {|first, options| first + options["by"] }
System.print(fn.call(1, by: 2)) // expect: 3

// In another call, and with an ordinary map.
System.print(Window.of(inner: Window.of(x: {"y": 1}))) // expect: {inner: {x: {y: 1}}}
System.print("%(Window.of(b: "c"))") // expect: {b: c}
