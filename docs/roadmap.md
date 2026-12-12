# Roadmap

What's next for Blue. What was found along the way, and how Mac OS was
brought up, are in [findings.md](findings.md) and [bring-up.md](bring-up.md).

## Next steps

Nothing is queued here just now: what comes next is on the list below, as programs need it.

## Planned, not started

Nothing is planned just now.

## When a program needs them

- What Blue's OpenGL leaves out ([3d.md](3d.md#what-it-leaves-out)), where a
  program needs more of it: antialiased polygons counted as a whole polygon
  rather than a triangle at a time (no seam across a quad whatever the
  blend), colour index's antialiasing and 16-bit indexes, and a front
  buffer that's shown at once.
- OpenGL's frames and vertices in the games: both changes for games short of
  time are made (a frame read back from the GPU while the guest waits for
  its turn, and a vertex cache in `glDrawElements`: [3d.md](3d.md#the-front-end),
  [presenting](3d.md#presenting-and-pacing)), measured in the tests
  (`BLUE_GL_BENCH=1`) but not yet in Quake III or Unreal Tournament:
  `BLUE_GL_PROFILE` there will say what they save. What wasn't done: the
  guest going on with the next frame while the GPU reads the last back (a
  frame later on the screen, and the guest's memory then written in the
  middle of the next frame).
- Exceptions in Multiprocessing Services tasks other than the blue one,
  sent to the task's exception queue as NanoKernel 2 does (with
  `MPSetExceptionHandler` and `MPThrowException`). Such a fault stops the
  run; none of Mac OS 9.1's or 9.2.2's tasks makes one.
- USB ([devices.md](devices.md#usb)): a USB 1.1 floppy drive's command
  set (UFI, over control/bulk/interrupt) for the test disk, to test Mac
  OS's floppy support as its bulk-only disk tests its mass storage; the
  host's high-speed bulk-only devices presented as full speed (their
  descriptors' packet sizes rewritten, transfers split and joined), if a
  device of the time is found that only connects at high speed; and the
  devices passed through remembered in the settings file, if connecting
  them each time proves a chore.
