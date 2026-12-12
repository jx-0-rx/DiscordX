[Español](MEDICIONES.md) · **English**

# Measurements

Discord is opened, scrolled for 60 seconds, left idle for 40, used for 5, left idle for another 40 and closed. "Without DXA" is the same program with the memory-freeing part off.

## On this PC

Windows 11, Ryzen AI 7 350 (16 threads), Radeon 860M integrated graphics and 12 GB of RAM. One run per case.

| | Without DXA | With DXA |
| --- | ---: | ---: |
| **Real RAM at rest** | 833 MB | **371 MB** |
| Task Manager RAM at rest | 594 MB | 35 MB |
| Windows-compressed memory (Discord) | 239 MB | 336 MB |
| Task Manager RAM while scrolling | 862 MB | 282 MB |
| PageFile freed on close | 4 MB | 16 MB |
| Written to PageFile while scrolling | 0.08 MB/s | 0.15 MB/s |
| Whole-PC disk while scrolling (read / write) | 0.4 / 0.7 MB/s | 5.3 / 0.7 MB/s |
| CPU at rest | **0.4%** | 2.6% |
| CPU while scrolling | **7.4%** | 9.1% |
| Processor energy at rest | **4.4 W** | 5.1 W |
| Processor energy while scrolling | **9.2 W** | 10.2 W |
| GPU at rest | almost 0% | almost 0% |
| GPU while scrolling | 3.0% | 3.0% |
| VRAM at rest | 262 MB | 261 MB |
| VRAM while scrolling | 198 MB | 193 MB |
| FPS while scrolling | 54 | 54 |
| First response after 40 s idle | 24 ms | 44 ms |

- **Real RAM** is the memory the PC recovers when Discord closes. It includes what Windows keeps compressed, which Task Manager does not show for Discord.
- **CPU** is the percentage of the whole processor. It adds Discord, DiscordX and Windows memory compression. With fewer threads, the percentage will be higher.
- **Disk and energy** are for the whole PC, so they include other open programs. The DXA run read more disk; we do not know how much is due to DXA because it was the first one done.
- In an earlier run, real RAM was 903 MB without DXA and 368 MB with DXA (`scripts/bench-v21-memoria-real-2026-12-11.json`).
- Windows-compressed memory attributable to Discord (real RAM minus Task Manager RAM) was 239 MB without DXA and 336 MB with DXA at rest. It is not the whole-PC `Memory Compression` process.

## On an 8 GB PC

Simulated on the same PC: 8 threads from the slow cores for Discord and 4 GB of RAM blocked, with memory almost full.

| | Without DXA | With DXA |
| --- | ---: | ---: |
| RAM freed on close | 93 MB | no measurable change |
| PageFile freed on close | 362 MB | 384 MB |
| CPU at rest (of 8 threads) | **11%** | 16% |
| CPU while scrolling (of 8 threads) | **31%** | 33% |
| Disk read while scrolling | **28 MB/s** | 80 MB/s |
| Written to PageFile while scrolling | 29 MB/s | 32 MB/s |
| FPS while scrolling | 54 | 53 |
| First response after 40 s idle | **38 ms** | 124 ms |

**Here DXA did not pay off** (measured with 21.0.1). With memory full, Windows already trims Discord on its own. A good part of the CPU and disk is Windows moving the whole PC's memory. That movement was already larger before opening Discord in the DXA run, so the exact difference is not reliable.

21.0.2 changes how DXA decides with full memory: it measures how long Discord takes to recover its own pages instead of assuming it is almost free. This test still needs to be repeated with it.

Data: [`bench-v21-equipos-2026-12-11.json`](../scripts/bench-v21-equipos-2026-12-11.json)

## What we do not know

- **How it does on other real PCs.** Everything was measured on one.
- **How it does on a very basic PC.** The 2-thread test was not done.
- **How it does with a weaker GPU.** We did not simulate it. Here Discord used 3% GPU while scrolling, and DXA did not change that figure.
- **How much it varies.** There are one or two runs per case; small differences may be chance.
- **How it does in calls, with games or after hours of use.** It has not been measured in this test.

## The full report

[BENCHMARK_COMPARATIVO.en.md](../BENCHMARK_COMPARATIVO.en.md) brings together three other tests. When reading it, keep in mind:

- **Its RAM is Task Manager RAM**, which does not count compressed memory. That is why figures like 18.7 MB appear.
- **Its CPU does not include Windows compression**, except where noted. Real usage is higher.
- **Its "PC free RAM" is indicative.** During the test it also changed because of other programs.
