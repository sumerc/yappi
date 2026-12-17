"""Check for sustained reference growth across profiling sessions.

With a CPython --with-pydebug build, run from the repository root:

    python3.12 -m pip install .
    python3.12 tests/refleak.py
    python3.12 tests/refleak.py calls
"""

import argparse
import asyncio
import gc
import subprocess
import sys
from array import array

import yappi


WARMUPS = 5
RUNS = 5


def calls():
    def square(n):
        return n * n

    # A compiler-interned name can be immortal and hide a missing DECREF.
    code = square.__code__
    square.__code__ = code.replace(co_name=f"{code.co_name}(n)")
    with yappi.run():
        for n in range(100):
            square(n)


def builtins():
    data = {}
    with yappi.run(builtins=True):
        for n in range(100):
            data.get(n)


def callbacks():
    ctx_id = 12345
    yappi.set_context_id_callback(lambda: ctx_id)
    yappi.set_context_name_callback(lambda: f"worker-{ctx_id}")
    yappi.set_tag_callback(lambda: 67890)
    calls()
    yappi.set_context_id_callback(None)
    yappi.set_context_name_callback(None)
    yappi.set_tag_callback(None)


def coroutines():
    async def suspend():
        await asyncio.sleep(0)

    yappi.set_clock_type("wall")
    with yappi.run():
        asyncio.run(suspend())


SCENARIOS = {fn.__name__: fn for fn in (calls, builtins, callbacks, coroutines)}


def profile(scenario):
    scenario()
    if not yappi.get_func_stats():
        raise RuntimeError(f"{scenario.__name__} produced no function stats")
    yappi.get_thread_stats()
    yappi.clear_stats()


def measure(run):
    # CPython's type lookup cache can retain names across profiling sessions.
    if hasattr(sys, "_clear_internal_caches"):
        clear_caches = sys._clear_internal_caches
    else:
        clear_caches = sys._clear_type_cache

    # Store raw counts so the measurements don't retain new Python integers.
    counts = array("q", [0]) * (WARMUPS + RUNS)
    for i in range(len(counts)):
        run()
        clear_caches()
        gc.collect()
        counts[i] = sys.gettotalrefcount()

    # Use the last warm-up as the baseline. Like CPython's regrtest -R,
    # only flag growth in every measured cycle, ignoring one-off cache fills.
    deltas = [counts[i] - counts[i - 1] for i in range(WARMUPS, len(counts))]
    return deltas, all(delta > 0 for delta in deltas)


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("scenario", choices=SCENARIOS, nargs="?")
    args = parser.parse_args()
    if not hasattr(sys, "gettotalrefcount"):
        parser.error(
            "sys.gettotalrefcount() requires CPython built with --with-pydebug"
        )
    if args.scenario:
        scenario = SCENARIOS[args.scenario]
        deltas, leaked = measure(lambda: profile(scenario))
        status = "FAIL" if leaked else "PASS"
        print(f"{status} {args.scenario}: reference deltas {deltas}", flush=True)
        return leaked

    # Prove the detector can see one extra reference per cycle.
    retained = []
    deltas, leaked = measure(lambda: retained.append(object()))
    if not leaked:
        sys.exit(f"Missed intentional reference leak: {deltas}")

    # Isolate scenarios but keep all repetitions in the same interpreter.
    failed = False
    for name in SCENARIOS:
        result = subprocess.run([sys.executable, __file__, name])
        if result.returncode:
            failed = True
    return failed


if __name__ == "__main__":
    sys.exit(main())
