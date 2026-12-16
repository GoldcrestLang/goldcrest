System.print("[" + "abc".format("5") + "]") // expect: [abc  ]
System.print("[" + "abc".format(">5.1") + "]") // expect: [    a]
System.print("[" + "abc".format("^6") + "]") // expect: [ abc  ]
System.print("[" + "abc".format(".0") + "]") // expect: []
System.print("[" + "abc".format("") + "]") // expect: [abc]

// The width is in characters, not bytes.
System.print("[" + "çé".format("4") + "]") // expect: [çé  ]
System.print("[" + "çéà".format(".2") + "]") // expect: [çé]
System.print("[" + "こんにちは".format(">7.3") + "]") // expect: [    こんに]

// A byte that is not valid.
System.print("\xff\xffa".format("5").count) // expect: 5
System.print("\xff\xffa".format(".2") == "\xff\xff") // expect: true

for (format in ["+5", "05", "f", "x"]) {
  var error = Fiber.new { "a".format(format) }.try()
  if (error != "Format '%(format)' is only for numbers.") System.print(error)
}
