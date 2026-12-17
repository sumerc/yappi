"""Run with an installed Yappi to compare wall profiling across batch sizes."""
import asyncio
import gc
import statistics
import time

import yappi


async def worker():
    for _ in range(4):
        await asyncio.sleep(0)


async def sample(size):
    tasks = [asyncio.create_task(worker()) for _ in range(size)]
    with yappi.run():
        start = time.perf_counter()
        await asyncio.gather(*tasks)
        elapsed = time.perf_counter() - start
    stats = yappi.get_func_stats()
    assert sum(s.ncall for s in stats if s.name == "worker") == size
    assert sum(s.ncall for s in stats if s.name == "sleep") == 4 * size
    yappi.clear_stats()
    return elapsed * 1000


async def main():
    yappi.set_clock_type("wall")
    await sample(64)
    for size in (16, 256, 1024, 4096, 8192):
        times = []
        for _ in range(5):
            gc.collect()
            times.append(await sample(size))
        print(f"{size:5d} tasks  {statistics.median(times):8.2f} ms")


if __name__ == "__main__":
    asyncio.run(main())
