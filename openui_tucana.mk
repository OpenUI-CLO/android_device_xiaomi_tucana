# OpenUI para el Xiaomi Mi Note 10 (tucana). System del QSSI 16 sin qssi.mk, que trae A/B virtual,
# SHIPPING_API_LEVEL 34 y ningun vendor (V4 de docs/vendor-android16.md).
$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit.mk)
# base.mk (QSSI) hereda build/target/product/verity.mk, que ya no existe en A16, si BOARD_AVB_ENABLE
# no es true. El producto se evalua antes que BoardConfig.mk: se fija aqui con el mismo valor.
BOARD_AVB_ENABLE := true
# Nombre de plataforma de QTI para sm6150. Solo lo define device/qcom/sm6150/sm6150.mk, que no se hereda.
# base.mk lo mete en QCOM_BOARD_PLATFORMS; sin el, is-vendor-board-platform,QCOM sale falso: los forks de
# LA.UM se saltan sus HAL y vendor_bootjars.mk reincluye dex_preopt.mk, que A16 rechaza.
MSMSTEPPE := sm6150
$(call inherit-product, device/qcom/qssi/common64.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/non_ab_device.mk)
# Casefold y projid en /data: pide CONFIG_UNICODE=y en el kernel (paso 26).
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)
$(call inherit-product, device/xiaomi/tucana/device.mk)

PRODUCT_NAME := openui_tucana
PRODUCT_DEVICE := tucana
PRODUCT_BRAND := Xiaomi
PRODUCT_MODEL := Mi Note 10
PRODUCT_MANUFACTURER := Xiaomi

# Con API 28 el 4.14 no se comprueba al arrancar: que check_vintf lo mire al compilar (DV14).
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := true
