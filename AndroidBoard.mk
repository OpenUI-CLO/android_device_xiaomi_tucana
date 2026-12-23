# OpenUI, tucana. Make rules that must exist before build/make/core/Makefile. Included by
# build/make/target/board/android-info.mk as $(TARGET_DEVICE_DIR)/AndroidBoard.mk, like the
# AndroidBoard.mk of the CLO targets.

# OpenUI (H4, h4-1): mount points of the stock firmware partitions in vendor.img: modem on
# /vendor/firmware_mnt and dsp on /vendor/dsp (rootdir/etc/fstab.default). /vendor is read-only, so
# fs_mgr cannot create them at boot, and a failed mount makes it run fsck -y on the stock partition.
# Same rule as CLO's core-utils/build/AndroidBoardCommon.mk, which this product does not include,
# without bt_firmware (H8) and without its symlinks in the root directory. /firmware, /dsp and
# /bt_firmware do not exist on this ROM: the symlink commands of init.qcom.rc fail on every boot
# with "Read-only file system" (seen from h3-4 on), and the root directory belongs to system.img.
# If a blob needs those paths, they go in BOARD_ROOT_EXTRA_SYMLINKS (h4-3; libadsprpc uses
# /vendor/dsp and does not need them). Listed in ALL_DEFAULT_INSTALLED_MODULES they become
# prerequisites of vendor.img (INTERNAL_VENDORIMAGE_FILES).
TUCANA_VENDOR_MOUNT_POINTS := \
    $(TARGET_OUT_VENDOR)/firmware_mnt \
    $(TARGET_OUT_VENDOR)/dsp \
    $(TARGET_OUT_VENDOR)/bt_firmware

$(TUCANA_VENDOR_MOUNT_POINTS):
	@echo "Creating mount point $@"
	@mkdir -p $@

ALL_DEFAULT_INSTALLED_MODULES += $(TUCANA_VENDOR_MOUNT_POINTS)
