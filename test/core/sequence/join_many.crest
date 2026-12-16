// A long sequence is joined in one go.
var string = (0...50000).join(" ")
System.print(string.count) // expect: 288889
System.print(string[0...11]) // expect: 0 1 2 3 4 5
System.print(string[-11..-1]) // expect: 49998 49999
System.print((0...50000).map {|i| "%(i)" }.count) // expect: 50000
