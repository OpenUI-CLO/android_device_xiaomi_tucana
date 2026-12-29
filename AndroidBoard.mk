# Make rules that must exist before build/make/core/Makefile. Included by
# build/make/target/board/android-info.mk as $(TARGET_DEVICE_DIR)/AndroidBoard.mk.

# Mount points of the stock firmware partitions in vendor.img (rootdir/etc/fstab.default). /vendor
# is read-only, so fs_mgr cannot create them at boot, and a failed mount makes it run fsck -y on the
# stock partition. Same rule as CLO's core-utils/build/AndroidBoardCommon.mk, which this product does
# not include, without its symlinks in the root directory; if a blob needs those paths, they go in
# BOARD_ROOT_EXTRA_SYMLINKS. In ALL_DEFAULT_INSTALLED_MODULES they become prerequisites of
# vendor.img.
TUCANA_VENDOR_MOUNT_POINTS := \
    $(TARGET_OUT_VENDOR)/firmware_mnt \
    $(TARGET_OUT_VENDOR)/dsp \
    $(TARGET_OUT_VENDOR)/bt_firmware

$(TUCANA_VENDOR_MOUNT_POINTS):
	@echo "Creating mount point $@"
	@mkdir -p $@

ALL_DEFAULT_INSTALLED_MODULES += $(TUCANA_VENDOR_MOUNT_POINTS)
