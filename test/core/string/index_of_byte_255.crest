// Every byte value can be looked for and looked past.
var ff = String.fromByte(255)
var text = "ab%(ff)cd%(ff)%(ff)e"
System.print(text.indexOf("%(ff)c"))          // expect: 2
System.print(text.indexOf("%(ff)%(ff)e"))     // expect: 5
System.print(text.indexOf("%(ff)%(ff)x"))     // expect: -1
System.print(text.contains("d%(ff)"))         // expect: true
System.print(text.replace("%(ff)%(ff)", "-").bytes.count) // expect: 7
