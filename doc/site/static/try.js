// The page to try Goldcrest in the browser. loadGoldcrest() is in goldcrest_try.js,
// which is built from doc/try/try.cpp.

const EXAMPLES = {
  hello: `System.print("Hello, Goldcrest!")`,

  formats: `var prices = {"tea": 2.5, "coffee": 3, "water": 0.75}
var total = 0

for (entry in prices) {
  System.print("%8(entry.key)%6.2(entry.value)")
  total += entry.value
}
System.print("%8("total")%6.2(total)")`,

  fibers: `// A fiber gives its values one at a time, whenever it is asked.
var fibonacci = Fiber.new {
  var a = 0
  var b = 1
  while (true) {
    Fiber.yield(a)
    b += a
    a = b - a
  }
}

for (i in 1..15) System.write("%(fibonacci.call()) ")
System.print()`,

  names: `class Window {
  static open(title, options) {
    System.print("%(title): %(options["width"]) x %(options["height"])")
  }
}

Window.open("Help", width: 400, height: 300)`,

  mistake: `var birds = ["wren", "goldcrest"]

System.print(birds.cout)`,

  fractal: `for (yPixel in 0...24) {
  var y = yPixel / 12 - 1
  for (xPixel in 0...80) {
    var x = xPixel / 30 - 2
    var x0 = x
    var y0 = y
    var iter = 0
    while (iter < 11 && x0 * x0 + y0 * y0 <= 4) {
      var x1 = (x0 * x0) - (y0 * y0) + x
      var y1 = 2 * x0 * y0 + y
      x0 = x1
      y0 = y1
      iter += 1
    }
    System.write(" .-:;+=xX$& "[iter])
  }
  System.print("")
}`
}

const RESULTS = {
  "": "no errors!",
  compile: "Compile error!",
  runtime: "Runtime error!",
  memory: "Out of memory!"
}

// Returns what came of running [source]. Each run has a VM and memory of its own, so
// none can leave anything behind for the next.
async function runGoldcrest(source) {
  const goldcrest = await loadGoldcrest({print: () => {}, printErr: () => {}})
  const call = (name, ...args) =>
      goldcrest.ccall(name, "string", args.map(() => "string"), args)
  try {
    const result = call("tryRun", source)
    return {result, output: call("tryOutput"), errors: call("tryErrors")}
  } catch (error) {
    // The only way out of the VM that is not a result.
    console.error(error)
    return {result: "memory", output: "", errors: "The script ran out of memory."}
  }
}

window.addEventListener("load", () => {
  const find = (selector) => document.querySelector(selector)
  const output = find("#try-output")
  const result = find("#try-result")
  const popup = find("#copied-popup p")
  const editor = CodeJar(find("#try-code"),
      withLineNumbers(Prism.highlightElement), {tab: "  "})

  const setInput = (source) => {
    output.textContent = "..."
    result.className = ""
    result.textContent = "no errors"
    editor.updateCode(source)
  }

  const run = async () => {
    const ran = await runGoldcrest(editor.toString())
    result.className = ran.result ? "error" : ""
    result.textContent = RESULTS[ran.result]

    // As text: the script may have printed anything.
    const errors = document.createElement("span")
    errors.className = "token error"
    errors.textContent = ran.errors
    output.replaceChildren(ran.output, errors)
  }

  const share = async () => {
    const code = LZString.compressToEncodedURIComponent(editor.toString())
    const page = location.href.split(/[?#]/)[0]
    await navigator.clipboard.writeText(page + "?code=" + code)
    popup.style.opacity = "1"
    setTimeout(() => { popup.style.opacity = "" }, 1000)
  }

  find("#try-run").onclick = run
  find("#share").onclick = share
  find("#try-code").addEventListener("keydown", (event) => {
    if (event.key != "Enter" || !(event.ctrlKey || event.metaKey)) return
    event.preventDefault()
    event.stopImmediatePropagation()
    run()
  }, {capture: true})

  for (const button of document.querySelectorAll("[data-example]")) {
    button.onclick = () => setInput(EXAMPLES[button.dataset.example])
  }

  const shared = new URLSearchParams(location.search).get("code")
  if (shared !== null) setInput(LZString.decompressFromEncodedURIComponent(shared) ?? "")
})
