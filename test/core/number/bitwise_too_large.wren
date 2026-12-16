// What an integer has no room for has no bits.
System.print(Num.infinity | 1) // expect: 1
System.print(-Num.infinity | 1) // expect: 1
System.print(Num.nan | 1) // expect: 1
System.print(1e300 | 1) // expect: 1
System.print(~Num.infinity) // expect: 4294967295
System.print(1 << Num.infinity) // expect: 1
