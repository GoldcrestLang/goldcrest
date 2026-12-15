// The name of the class is a constant already when the class comes.
var name = "Foo"

class Foo {
  bar { 1 }
  bar { 2 } // expect error
}
