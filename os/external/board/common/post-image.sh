#!/bin/sh
# After the kernel and the system are built: the BLUE drive's small, empty exFAT file system (data.exfat), then the
# whole disk image (genimage), as board/BOARD/genimage.cfg describes it. BR2_ROOTFS_POST_SCRIPT_ARGS is BOARD.
set -eu

board_dir=$BR2_EXTERNAL_BLUE_PATH/board/$2
cd "$BINARIES_DIR"

rm -f data.exfat
truncate -s 64M data.exfat
mkfs.exfat -L BLUE data.exfat > /dev/null

# (the PC's: Blue's icon and label for an Intel Mac's startup manager, board/x86_64/mkicns.py and disk_label*)
if [ -f "$board_dir/mkicns.py" ]; then
	python3 "$board_dir/mkicns.py" "${BLUE_TREE:-$BR2_EXTERNAL_BLUE_PATH/../..}/art/png" VolumeIcon.icns
	cp "$board_dir/disk_label" "$board_dir/disk_label_2x" .
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
rm -rf "$BUILD_DIR/genimage.tmp"
genimage --rootpath "$tmp" --tmppath "$BUILD_DIR/genimage.tmp" --inputpath "$BINARIES_DIR" \
	--outputpath "$BINARIES_DIR" --config "$board_dir/genimage.cfg"
