// Handle empty map.
System.print({}.toString)             // expect: {}

// Does not quote strings.
System.print({"1": "2"}.toString) // expect: {1: 2}

// Nested maps.
System.print({1: {2: {}}}) // expect: {1: {2: {}}}

// Calls toString on elements.
class Foo {
  construct new() {}
  toString { "Foo.toString" }
}

System.print({1: Foo.new()}) // expect: {1: Foo.toString}

// The entries are in the order they were added.
System.print({5: 6, 1: 2, 3: 4}) // expect: {5: 6, 1: 2, 3: 4}

// TODO: Handle maps that contain themselves.
