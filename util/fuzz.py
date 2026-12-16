#!/usr/bin/env python3
"""Runs the fuzzer of test/fuzz with AFL++ on all cores, starting from the test
suite.

    python3 util/fuzz.py build/fuzz/goldcrest_fuzz [--minutes 10] [--out build/fuzz/out]

With --cmplog, the same fuzzer built with AFL_LLVM_CMPLOG=1, some of the cores look
at what the VM compares its input to.

The inputs that crash the VM are listed at the end. To see one again, give its file
to the fuzzer. The next run goes on from where this one was.
"""

import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent

# These only take long.
SKIPPED = ("benchmark", "limit")

MAX_LENGTH = 8192

# How an instance chooses what to change next. Each has its own way.
SCHEDULES = ("fast", "explore", "coe", "lin", "quad", "exploit", "rare")

ENVIRONMENT = {
    # A crash has to end the process, and looking up names is slow.
    "ASAN_OPTIONS": "abort_on_error=1:detect_leaks=0:symbolize=0",
    "AFL_AUTORESUME": "1",
    # Trying out the seeds takes a minute otherwise.
    "AFL_FAST_CAL": "1",
    "AFL_FINAL_SYNC": "1",
    "AFL_NO_UI": "1",
    # These are about settings of the machine that cost speed, not results.
    "AFL_I_DONT_CARE_ABOUT_MISSING_CRASHES": "1",
    "AFL_SKIP_CPUFREQ": "1",
}


def copy_seeds(folder):
  shutil.rmtree(folder, ignore_errors=True)
  folder.mkdir(parents=True)
  for test in (ROOT / "test").rglob("*.crest"):
    name = test.relative_to(ROOT / "test")
    if name.parts[0] in SKIPPED or test.stat().st_size > MAX_LENGTH:
      continue
    shutil.copyfile(test, folder / "_".join(name.parts))


def start(index, args, fuzzer, out, seeds):
  name = "main" if index == 0 else f"job{index}"
  command = [
      "afl-fuzz", "-M" if index == 0 else "-S", name,
      "-i", seeds, "-o", out / "jobs", "-x", ROOT / "test" / "fuzz" / "goldcrest.dict",
      "-V", str(int(args.minutes * 60)), "-t", "2000", "-G", str(MAX_LENGTH),
      "-p", SCHEDULES[index % len(SCHEDULES)],
      # Put parts of other scripts in, and do not go through each byte: there are
      # too many of them in the seeds.
      "-u", "-z",
  ]
  if index % 2 == 0: command += ["-a", "text"]
  if args.cmplog and index % 4 == 1:
    command += ["-c", pathlib.Path(args.cmplog).resolve()]

  log = out / f"{name}.log"
  with open(log, "w") as output:
    process = subprocess.Popen([*command, "--", fuzzer], stdout=output,
                               stderr=subprocess.STDOUT,
                               env={**ENVIRONMENT, **os.environ})
  return process, log


def find_crashes(out):
  return set((out / "jobs").glob("*/crashes*/id:*"))


def main():
  parser = argparse.ArgumentParser(description=__doc__,
      formatter_class=argparse.RawDescriptionHelpFormatter)
  parser.add_argument("fuzzer")
  parser.add_argument("--cmplog")
  parser.add_argument("--minutes", type=float, default=10)
  parser.add_argument("--jobs", type=int, default=os.cpu_count())
  parser.add_argument("--out", type=pathlib.Path)
  args = parser.parse_args()

  if shutil.which("afl-fuzz") is None:
    sys.exit("afl-fuzz is not in PATH: install AFL++.")

  fuzzer = pathlib.Path(args.fuzzer).resolve()
  out = (args.out or fuzzer.parent / "out").resolve()
  seeds = out / "seeds"
  copy_seeds(seeds)

  before = find_crashes(out)
  jobs = [start(i, args, fuzzer, out, seeds) for i in range(args.jobs)]
  deadline = time.monotonic() + args.minutes * 60 + 10
  failed = False
  for process, log in jobs:
    try:
      process.wait(max(0, deadline - time.monotonic()))
    except subprocess.TimeoutExpired:
      # It looks at the clock only between two scripts. It saves all on this, too.
      process.terminate()
      process.wait()
      continue
    if process.returncode != 0:
      print(f"A job failed, see {log}")
      failed = True

  subprocess.run(["afl-whatsup", "-s", "-d", out / "jobs"], check=False)
  found = sorted(find_crashes(out) - before)
  for crash in found:
    print(crash)
  print(f"{len(found)} crashes")
  return 1 if found or failed else 0


if __name__ == "__main__":
  sys.exit(main())
