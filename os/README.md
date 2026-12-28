# os: Blue's bootable images

Buildroot's external tree and the scripts that build and try the images
that start a PC or a Raspberry Pi 5 straight into Blue. See
[docs/bootable.md](../docs/bootable.md).

```sh
os/build.sh x86_64|rpi5       # build/os/blue-TARGET.img
os/run-qemu.sh x86_64|rpi5    # try it in QEMU
```
