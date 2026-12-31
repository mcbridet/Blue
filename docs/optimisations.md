# Performance ideas to investigate

These five proposals need measurements before implementation. For the options
already available in **Mac & Startup**, see the [user guide](guide.md#opening-blue-from-the-desktop).

For each experiment, profile a real app, repeat the same task on the same host
with and without the change, and report median elapsed time and the range.
Keep the guest, disk contents, CPU model and display settings fixed. Use
Unlimited CPU Throttle and record whether Fast Start is enabled. Check results
against the existing implementation before drawing conclusions about speed.

## Native memory operations

Look for large copies or fills in `BlockMove`, `memcpy` and `memset` that a
host routine could handle faster. Earlier [JIT measurements](jit.md) put
`BlockMove` and its relatives at just 1–2% of host time during CD boots and
game startup. Many calls copied a single byte. Revisit this when profiling
shows a workload dominated by larger transfers.

Compare the resulting bytes for overlapping buffers, unaligned addresses and
page crossings. Preserve guest faults, framebuffer write tracking and code
invalidation. Fall back to guest execution for device memory.

## Native QuickDraw

Profile Finder scrolling, window moves and a 2D game. If `CopyBits` or solid
fills dominate, start with a common pixel format and a simple clipping region.
Compare screenshots pixel for pixel, including overlapping rectangles,
indexed colour, unusual row strides and non-default transfer modes. Keep
unsupported cases in QuickDraw.

## Fast disk I/O

Measure host I/O, guest transfer delays and CPU time separately during a large
Finder copy, an installation and movie playback. Experiment with reducing the
delay only where it accounts for a substantial part of elapsed time.

Blue charges guest time for transfers so the Mac OS 9 installer can observe
its engine running. Playback also depends on disk and audio timing staying in
step. Check copied files, installer completion, playback duration and audio
continuity. See [timing observations](findings.md) and `src/nk.c`.

## Native math

Identify frequently called guest maths routines in a rendering or scientific
workload. Compare host implementations against the guest for rounding modes,
exception flags, NaNs, signed zero and very small values. Measure the cost of
crossing into host code and verify the application's final output.

## Persistent JIT cache

Measure how much of a second boot or app launch goes into translating the
same blocks again. Compare that cost with reading and validating a cache.
Start by saving block locations and recompiling from verified guest bytes.

Invalidate stale entries when guest code, Blue's translator, CPU settings or
host features change. Never trust cached executable bytes or reuse process
pointers. Test cold and warm launches, changed code and corrupt cache files;
discard unusable entries and translate normally.
