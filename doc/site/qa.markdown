^title Q & A

## Is this Wren?

It was. Goldcrest is a fork of [Wren][], made from its main branch of November
2025. The design of the language, most of its core library and a good part of this
documentation are the work of Bob Nystrom and the other [authors][] of Wren. If you
know Wren, you know nearly all of Goldcrest.

[wren]: https://wren.io
[authors]: https://github.com/wren-lang/wren/blob/main/AUTHORS

## Then why a fork?

To change things that Wren can't change without breaking what others have built on
it:

 *  **The language.** Goldcrest has [assignment operators][] like `+=`, [named
    arguments][], and [formats][] for numbers in strings.

 *  **The API.** It is made for C++ and uses what C++ is good at: a function becomes a
    method of a script in one line, and handles release themselves. Wren's API is in
    C, so that programs in C can use it. Those can't use Goldcrest.

 *  **The virtual machine.** It is [about 1.5 times as fast][performance] on Wren's own
    benchmarks, and the host can stop a script that never ends.

[assignment operators]: variables.html#assignment
[named arguments]: method-calls.html
[formats]: values.html#interpolation
[performance]: performance.html

## Do my Wren scripts run on it?

[Nearly always][coming]. Scripts that use what Goldcrest has added do not run on Wren,
though, which is why they end in `.crest`.

[coming]: coming-from-wren.html

## Why that name?

The goldcrest is the smallest bird of Europe, smaller even than the wren, and it wears a
golden crown.

## Why not Lua?

[Lua][] is small, simple and fast, and it may well be the right choice for you. But
it is unusual if you are used to languages like C++, Java or Python: lists start at
1, and instead of classes it has metatables to build them from.

This is a class in Lua:

<pre class="snippet" data-lang="lua">
Account = {}
Account.__index = Account

function Account.create(balance)
   local acnt = {}             -- our new object
   setmetatable(acnt,Account)  -- make Account handle lookup
   acnt.balance = balance      -- initialize our object
   return acnt
end

function Account:withdraw(amount)
   self.balance = self.balance - amount
end

-- create and use an Account
account = Account.create(1000)
account:withdraw(100)
</pre>

And this is the same one in Goldcrest:

<pre class="snippet">
class Account {
  construct new(balance) { _balance = balance }
  withdraw(amount) { _balance -= amount }
}

// create and use an Account
var account = Account.new(1000)
account.withdraw(100)
</pre>

[lua]: https://www.lua.org

## Why C++26, when so many compilers don't know it yet?

Because the code gets shorter and safer with it, both in the VM and in programs that
embed it. It does cost something: you need a recent compiler, and platforms that only
have an old one are out of reach.

## Can I run scripts I don't trust?

A script can only do what you let it: it has no access to files, the network or
anything else that your program does not offer it. One that never ends can be stopped
with [`interrupt`][interrupt], and endless recursion is a runtime error.

There are limits to that. Goldcrest does not restrict how much memory a script uses,
and although a [fuzzer][] keeps looking for scripts that crash the VM, nobody can
promise that there are none. If a lot is at stake, run the VM in a process of its own.

[interrupt]: embedding/configuring-the-vm.html#interrupt
[fuzzer]: contributing.html#fuzzing

## Why compile to bytecode?

The [performance page][performance] has more details, but the short answer is that
bytecode is a nice trade-off between performance and simplicity. Also:

 *  Many devices like iPhones and game consoles don't allow executing code
    generated at runtime, which rules out just-in-time compilation.

 *  [Fibers][] are a really powerful tool, and implementing them is straightforward in
    a bytecode VM that doesn't use the native stack.

[fibers]: concurrency.html

## Why is the VM stack-based instead of register-based?

A stack-based VM has short instructions, which find their operands on top of the
stack. `a = b + c` takes four of them: push `b`, push `c`, add, store `a`. In a
register-based VM like Lua's it can be a single, larger one that says where all three
are.

Fewer instructions are often faster, but they are also more work for the compiler, and
Goldcrest's is supposed to stay simple. It would not gain as much either. Operators
are methods in Goldcrest, and any class can define them. A method expects its
arguments next to each other on top of the stack, so they would have to be copied
there anyway.

What Goldcrest does instead is to have instructions of its own for the operators that
are used the most. `+` on numbers or strings is done right there. Only for other types
does it become a method call.

## Where is the command-line tool?

There is none. Goldcrest is made to be embedded, and what a script can do is up to the
host. To try out the language, there is a [page that runs it in the browser](try), and
[`goldcrest_test`][trying] for scripts in files.

[trying]: getting-started.html#trying-out-the-language
