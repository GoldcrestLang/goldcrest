// The body of a loop outside of any block.
var i = 0
while ((i = i + 1) < 3) System.print(i)
// expect: 1
// expect: 2

i = 0
while ((i = i + 1) < 3) continue
System.print(i) // expect: 3

while (true) break
for (j in 1..3) break
System.print("done") // expect: done
