// Long strings are searched another way than short ones: both must find the same.
var filler = "ab" * 60
var wrong = 0
for (needle in ["x", "abx", "bax", "abaabx", "xab"]) {
  for (copies in 1..5) {
    var before = filler * copies
    var string = before + needle + filler
    if (string.indexOf(needle) != before.count) wrong = wrong + 1
    if (string.indexOf(needle, before.count) != before.count) wrong = wrong + 1
    if (string.indexOf(needle, before.count + 1) != -1) wrong = wrong + 1
    if ((before + needle).indexOf(needle) != before.count) wrong = wrong + 1
    if (before.contains(needle)) wrong = wrong + 1
  }
}
System.print(wrong) // expect: 0
